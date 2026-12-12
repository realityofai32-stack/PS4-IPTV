// NG25, PC: the subtitle check after a stop (app/subtitle_check_service.h) end to end over HTTP: the app's own HTTP
// client (libcurl) reads byte ranges of NG24's layout films from tests/v7-ng25/serve_films.py, as the app would read a
// provider's film after it stopped. Checks: the verdicts and rescued files; the redirect to another host (with the
// ranges, the User-Agent and the stream's own header on every request); a server that ignores ranges or refuses;
// a stream opening while a check reads (netguard: stopped at once, queued again, finished later); the quiet time.
//
//   subcheck_http_it <layouts folder> <port>     (tests/v7-ng25/subcheck_http_it.sh builds and runs it)

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <zlib.h>

#include "../host/mkv_test_writer.h"
#include "../../src/app/subtitle_check_service.h"
#include "../../src/core/json.h"
#include "../../src/network/http.h"
#include "../../src/network/netguard.h"
#include "../../src/platform/clock.h"
#include "../../src/platform/fs.h"

namespace {

    int failures = 0, checks = 0;

    void check(bool ok, const std::string &what) {
        checks++;
        if (!ok) {
            failures++;
        }
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    }

    std::string base;

    json::Value serverLog() {
        http::Request q;
        q.url = base + "/_log";
        json::Value v;
        json::parse(http::get(q).body, v);
        return v;
    }

    void resetLog() {
        http::Request q;
        q.url = base + "/_reset";
        http::get(q);
    }

    struct Rig {
        JobSystem jobs;
        std::string dir;
        std::vector<std::string> toasts;
        std::unique_ptr<SubtitleCheckService> service;

        explicit Rig(const std::string &data) {
            jobs.setWorkerExitHook([] { http::releaseThreadResources(); });
            jobs.start(2);
            service.reset(new SubtitleCheckService(jobs, data, [this](const std::string &m) { toasts.push_back(m); }));
            dir = service->dir();
        }

        ~Rig() {
            service.reset();
            jobs.stop();
        }

        // the app's frame loop until `done` or `seconds`
        bool run(double seconds, const std::function<bool()> &done, bool streamOpen = false) {
            const double until = clockx::monotonic() + seconds;
            while (clockx::monotonic() < until) {
                service->update(streamOpen, false, clockx::monotonic());
                jobs.pump();
                if (done()) {
                    return true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
            return false;
        }
    };

    SubtitleCheckService::Request request(const std::string &mode, const std::string &file, const std::string &key,
                                          bool header = true) {
        SubtitleCheckService::Request r;
        r.key = subcheck::key(key);
        r.address = base + "/" + mode + "/" + file;
        r.userAgent = "V7-test-agent/1.0";
        if (header) {
            r.headers = {"X-V7-Test: stream-header"};   // an add-on stream's own header
        }
        r.watched = {{4, "tur", "subrip", 120, 0}, {5, "eng", "subrip", 0, 0}};
        return r;
    }

    bool recorded(Rig &rig, const std::string &key) {
        subcheck::Record r;
        return subcheck::load(rig.dir, subcheck::key(key), r);
    }

    // the record is written on the worker; the completion (the message) runs at a later frame
    void settle(Rig &rig) { rig.run(0.5, [] { return false; }); }
}

int main(int argc, char **argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: %s <layouts folder> <port>\n", argv[0]);
        return 2;
    }
    base = std::string("http://127.0.0.1:") + argv[2];
    http::globalInit("", "V7-app-default/1.0");
    const char *tmp = std::getenv("PS4IPTV_TEST_TMP");
    const std::string data = fs::join(tmp && *tmp ? tmp : ".", "subcheck-http-" + std::to_string(clockx::unixNow()));
    fs::ensureDir(data);
    Rig rig(data);

    // 1. text after the film, behind a redirect to another host (an Xtream film: no header lines of its own): rescued;
    // every request ranged, with mpv's User-Agent
    resetLog();
    rig.service->request(request("redir", "ng22-subs-normal-subs-at-end.mkv", "at-end", false));
    const double asked = clockx::monotonic();
    double started = -1;
    check(rig.run(60, [&] {
        const bool seen = !serverLog().items().empty();
        const bool done = recorded(rig, "at-end");
        if (started < 0 && (seen || done)) {
            started = clockx::monotonic();
        }
        return done;
    }), "at the end: checked");
    settle(rig);
    check(started - asked >= SubtitleCheckService::QUIET_SECONDS - 0.1, "at the end: started after the quiet time");
    subcheck::Record r;
    subcheck::load(rig.dir, subcheck::key("at-end"), r);
    const subcheck::TrackRecord *tur = subcheck::find(r, 4);
    check(r.error.empty() && tur && tur->where == "AT THE END" && tur->lines == 35 && !tur->file.empty(),
          "at the end: rescued 35 lines (" + r.summary + ")");
    check(rig.toasts.size() == 1 && rig.toasts[0].find("{0}") == std::string::npos,
          "at the end: one message for the viewer");
    int ranged = 0, other = 0, agents = 0, headers = 0, second = 0;
    const json::Value log1 = serverLog();
    for (const auto &e: log1.items()) {
        if (e["path"].asString().rfind("/_", 0) == 0) continue;
        ranged += !e["range"].asString().empty();
        other += e["range"].asString().empty();
        agents += e["agent"].asString() == "V7-test-agent/1.0";
        headers += e["test"].asString().empty();
        second += e["host"].asString() == "127.0.0.2";
    }
    check(other == 0 && ranged > 0, "at the end: every request a byte range (" + std::to_string(ranged) + ")");
    check(agents == ranged && headers == ranged, "at the end: the stream's User-Agent on every request, no header");
    check(second > 0, "at the end: the redirect to the streaming server was followed");

    // 1b. a stream with its own header lines is never redirected to another host (network/http_policy.h: the headers
    // can carry credentials): the check fails, as kept, and no header leaves for the other host
    resetLog();
    rig.service->request(request("redir", "ng22-subs-normal-subs-at-start.mkv", "redirect-header"));
    rig.run(30, [&] { return recorded(rig, "redirect-header"); });
    subcheck::Record rh;
    const bool rhKept = subcheck::load(rig.dir, subcheck::key("redirect-header"), rh);
    check(rhKept && rh.error == "redirect refused", "header + redirect to another host: refused (" + rh.error + ")");
    int toSecond = 0, withHeader = 0;
    const json::Value log2 = serverLog();
    for (const auto &e: log2.items()) {
        toSecond += e["host"].asString() == "127.0.0.2";
        withHeader += e["test"].asString() == "stream-header";
    }
    check(toSecond == 0 && withHeader > 0, "header + redirect: the header went to the stream's own host only");

    // 2. the same film again: not checked twice
    resetLog();
    rig.service->request(request("redir", "ng22-subs-normal-subs-at-end.mkv", "at-end"));
    rig.run(SubtitleCheckService::QUIET_SECONDS + 3, [] { return false; });
    check(serverLog().items().empty(), "checked before: not read again");

    // 3. in place, empty, undeclared
    for (const auto &c: std::vector<std::pair<std::string, std::string>>{
            {"ng22-subs-normal-interleaved.mkv", "IN PLACE"}, {"ng22-subs-normal-empty.mkv", "EMPTY"},
            {"ng22-subs-normal-undeclared.mkv", "UNDECLARED"}}) {
        const size_t before = rig.toasts.size();
        rig.service->request(request("plain", c.first, c.first));
        rig.run(90, [&] { return recorded(rig, c.first); });
        settle(rig);
        subcheck::Record x;
        subcheck::load(rig.dir, subcheck::key(c.first), x);
        const subcheck::TrackRecord *t = subcheck::find(x, 4);
        check(t && t->where == c.second && t->file.empty(), c.first + ": " + c.second);
        check(rig.toasts.size() == before + (c.second == "IN PLACE" ? 0 : 1),
              c.first + (c.second == "IN PLACE" ? ": no message" : ": a message"));
    }

    // 4. a server that ignores ranges, one that refuses: kept as failed (tried again after a day), no message
    for (const auto &mode: {std::string("norange"), std::string("forbid")}) {
        const size_t before = rig.toasts.size();
        rig.service->request(request(mode, "ng22-subs-normal-subs-at-start.mkv", mode));
        rig.run(30, [&] { return recorded(rig, mode); });
        settle(rig);
        subcheck::Record x;
        const bool kept = subcheck::load(rig.dir, subcheck::key(mode), x);
        check(kept && !x.error.empty() && x.tracks.empty(), mode + ": failed (" + x.error + ")");
        check(rig.toasts.size() == before, mode + ": no message");
        check(!subcheck::due(rig.dir, subcheck::key(mode), clockx::unixNow()), mode + ": not tried again at once");
    }

    // 5. a stream opens while a check reads: stopped at once, nothing kept, done once nothing plays again
    rig.service->request(request("slow", "ng22-subs-normal-subs-at-start.mkv", "interrupted"));
    resetLog();
    rig.run(20, [&] { return !serverLog().items().empty(); });   // reading
    netguard::streamOpening();                                    // Playback::open, before mpv connects
    const double opened = clockx::monotonic();
    rig.run(5, [] { return false; }, true);                       // the player plays
    const size_t afterOpen = serverLog().items().size();
    rig.run(2, [] { return false; }, true);
    check(!recorded(rig, "interrupted"), "interrupted: nothing kept");
    check(serverLog().items().size() == afterOpen, "interrupted: no request while the stream plays");
    (void) opened;
    check(rig.run(120, [&] { return recorded(rig, "interrupted"); }), "interrupted: checked once nothing played");
    subcheck::Record y;
    subcheck::load(rig.dir, subcheck::key("interrupted"), y);
    const subcheck::TrackRecord *s = subcheck::find(y, 4);
    check(s && s->where == "AT THE START" && s->lines == 35, "interrupted: then rescued");

    // 6. a zlib-compressed text track (ContentCompAlgo 0; this program has zlib as the console build has)
    {
        mkvtest::Film f;
        f.layout = mkvtest::Layout::AtStart;
        f.zlib = [](const std::string &in) {
            uLongf n = compressBound((uLong) in.size());
            std::string out(n, '\0');
            compress((Bytef *) &out[0], &n, (const Bytef *) in.data(), (uLong) in.size());
            out.resize(n);
            return out;
        };
        const mkvtest::Made m = mkvtest::make(f);
        mkvtest::Memory src(m.bytes);
        const mkvscan::Result z = mkvscan::scan(src, mkvscan::Limits(), nullptr);
        const mkvscan::Track *t = z.track(3);
        check(t && t->compression == 0 && t->complete && t->lines.size() == (size_t) m.turLines
              && !t->lines.empty() && t->lines[0].text == mkvtest::turText(0),
              "zlib-compressed track: collected and inflated (" + z.summary() + ")");
    }

    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
