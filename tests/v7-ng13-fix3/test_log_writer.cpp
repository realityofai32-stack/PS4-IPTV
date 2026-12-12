// NG13-FIX3: the log's writer thread (src/platform/log.cpp). The NG13-FIX2 console report showed one log line costing
// the main thread 16-138 ms (the file's flush on /data). Now a caller only formats and queues the line. Checked here:
// a slow drive no longer slows the caller; every line reaches the file, in each thread's order and without loss;
// an error is in the file when LOG_E returns; flush(), copyLogTo, re-init and shutdown see every line; lines after
// shutdown are still written (by their caller).
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

#include "platform/clock.h"
#include "platform/log.h"

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static std::string readAll(const std::string &p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static size_t count(const std::string &text, const std::string &what) {
    size_t n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) n++;
    return n;
}

int main() {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    char tmpl[] = "/tmp/v7-ng13fix3-log-XXXXXX";
    REQUIRE(mkdtemp(tmpl));
    const std::string dir = tmpl, file = dir + "/log.txt";
    diag::init(dir);
    REQUIRE(diag::fileStatus().ok && diag::testWriterRunning());

    // 1. a drive that takes 20 ms a write (the console: 16-17 ms, up to 138): the caller does not wait for it
    diag::testWriteDelay(20);
    double worst = 0, total = 0;
    for (int i = 0; i < 60; i++) {
        const double t0 = clockx::monotonic();
        LOG_I("player", "HW1_PLAYBACK pos=%d.000 hwdec=ps4-copy AO=sdl drops=0", i);
        const double ms = (clockx::monotonic() - t0) * 1000;
        worst = std::max(worst, ms);
        total += ms;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    printf("caller with a 20 ms drive: mean %.3f ms, worst %.3f ms a line\n", total / 60, worst);
    REQUIRE(worst < 5.0);
    // an error waits until it is in the file
    const double e0 = clockx::monotonic();
    LOG_E("hwdec", "error-marker-before-exit");
    const double errorMs = (clockx::monotonic() - e0) * 1000;
    REQUIRE(readAll(file).find("error-marker-before-exit") != std::string::npos);
    printf("an error waited %.1f ms for the drive\n", errorMs);
    REQUIRE(errorMs >= 15);
    REQUIRE(count(readAll(file), "HW1_PLAYBACK") == 60);   // written before the error: in order
    // NG20-FIX1: errors others report (mpv, FFmpeg) are only queued: a dump of 100 of them never holds the caller
    {
        double worstQueued = 0;
        const double q0 = clockx::monotonic();
        for (int i = 0; i < 100; i++) {
            const double t0 = clockx::monotonic();
            diag::writeQueued(diag::Level::Error, "mpv/libmpv_render", "queued-error " + std::to_string(i));
            worstQueued = std::max(worstQueued, (clockx::monotonic() - t0) * 1000);
        }
        const double allMs = (clockx::monotonic() - q0) * 1000;
        printf("100 queued errors with a 20 ms drive: %.1f ms in all, worst %.3f ms\n", allMs, worstQueued);
        REQUIRE(worstQueued < 5.0 && allMs < 50);
        diag::flush();
        const std::string text = readAll(file);
        REQUIRE(count(text, "queued-error ") == 100);
        REQUIRE(text.find("queued-error 0\n") < text.find("queued-error 99\n"));   // in order
        REQUIRE(text.find("E mpv/libmpv_render queued-error 7") != std::string::npos);   // still an error line
    }
    diag::testWriteDelay(0);
    const diag::WriterStats w = diag::writerStats(true);
    printf("writer: %llu lines in %llu writes, worst %.1f ms, at most %llu waiting\n", (unsigned long long) w.lines,
           (unsigned long long) w.writes, w.worstWriteMs, (unsigned long long) w.mostQueued);
    REQUIRE(w.running && w.lines >= 161 && w.writes >= 2 && w.worstWriteMs >= 15 && w.mostQueued >= 1);
    REQUIRE(diag::writerStats().lines == 0);   // restarted

    // 2. four threads at once (mpv, motion workers, main): every line, each thread's lines in its order
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; t++) {
        threads.emplace_back([t] {
            for (int i = 0; i < 2000; i++) LOG_I("motion", "thread %d line %05d", t, i);
        });
    }
    for (auto &t: threads) t.join();
    diag::flush();
    std::string text = readAll(file);
    for (int t = 0; t < 4; t++) {
        size_t at = 0;
        for (int i = 0; i < 2000; i++) {
            char want[64];
            snprintf(want, sizeof(want), "thread %d line %05d", t, i);
            const size_t next = text.find(want, at);
            REQUIRE(next != std::string::npos);
            at = next;
        }
    }
    REQUIRE(diag::recent(400).size() == 400);   // the screen's recent lines as before

    // 3. copyLogTo has every line
    LOG_I("test", "copy-marker");
    std::string error;
    REQUIRE(diag::copyLogTo(dir + "/copy.txt", error));
    REQUIRE(readAll(dir + "/copy.txt").find("copy-marker") != std::string::npos);

    // 4. shutdown while threads log: nothing lost, later lines written by their callers
    diag::testWriteDelay(3);
    std::atomic<bool> go{true};
    std::atomic<int> logged{0};
    std::thread busy([&] {
        while (go) { LOG_I("busy", "busy line %d", logged.load()); logged++; }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    diag::shutdown();
    REQUIRE(!diag::testWriterRunning());
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    go = false;
    busy.join();
    diag::testWriteDelay(0);
    text = readAll(file);
    const size_t inFile = count(text, "I busy");
    printf("during shutdown: %d logged, %zu in the file (the rest after the file was closed)\n", logged.load(), inFile);
    REQUIRE(inFile > 0 && inFile <= (size_t) logged.load());
    for (size_t i = 0; i < inFile; i++) {   // no gap: the first inFile lines, in order
        REQUIRE(text.find("busy line " + std::to_string(i) + "\n") != std::string::npos);
    }

    // 5. a new log (second init): its own file, the writer running again
    diag::init(dir + "/again");
    REQUIRE(diag::testWriterRunning());
    LOG_I("test", "after-reinit");
    diag::shutdown();
    REQUIRE(readAll(dir + "/again/log.txt").find("after-reinit") != std::string::npos);
    LOG_W("test", "after-shutdown: no file, still recent");
    REQUIRE(diag::recent(1).back().find("after-shutdown") != std::string::npos);

    // 6. init again and leave it running: the process end stops the writer (no std::terminate)
    diag::init(dir + "/third");
    LOG_I("test", "left-running");
    printf("log writer PASS\n");
    REQUIRE(std::system(("rm -rf '" + dir + "'").c_str()) == 0);
    return 0;
}
