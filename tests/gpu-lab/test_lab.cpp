// SPDX-License-Identifier: GPL-3.0-only
// PC test of the whole lab on the simulated GPU (fake_gpu.h): a clean run, and every way it can go wrong. With
// LAB_FULL it only does one clean run at the console's picture size.

#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <sys/wait.h>
#include <unistd.h>

#include "../../src/platform/fs.h"
#include "fake_gpu.h"
#include "gpu.h"
#include "lab.h"

static int checks = 0, failures = 0;

#define REQUIRE(x) do { checks++; if (!(x)) { failures++; printf("FAIL %s:%d (%s): %s\n", __FILE__, __LINE__, \
    current.c_str(), #x); } } while (0)

static std::string current, root;

static const char *const ALL[] = {"driver", "memory", "label", "fill", "copy", "caches", "halve", "search", "between", "job",
                                  "sustained", "no-state", "queue", "piglet", "piglet-thread", "piglet-queue"};

// the journal's steps: id -> "state<tab>detail"
static std::map<std::string, std::string> journal() {
    std::string text;
    fs::readFile(fake::data + "journal.txt", text, 1 << 20);
    std::map<std::string, std::string> out;
    size_t at = text.find('\n');
    while (at != std::string::npos && at + 1 < text.size()) {
        const size_t end = text.find('\n', at + 1);
        const std::string line = text.substr(at + 1, end - at - 1);
        const size_t tab = line.find('\t');
        if (tab != std::string::npos) {
            out[line.substr(0, tab)] = line.substr(tab + 1);
        }
        at = end;
    }
    return out;
}

static std::string state(const std::string &id) {
    const std::string s = journal()[id];
    return s.substr(0, s.find('\t'));
}

static std::string logText() {
    std::string text;
    fs::readFile(fake::data + "gpulab.log", text, 1 << 22);
    return text;
}

static void fresh(const char *name) {
    current = name;
    fake::reset();
    fake::data = root + "/" + name + "/";
    fs::ensureDir(fake::data);
    fake::usb = root + "/" + name + "-usb/";
    fs::ensureDir(fake::usb);
}

// The given steps have this state; every other step has `rest`.
static void expectOnly(const std::map<std::string, std::string> &special, const std::string &rest) {
    for (const char *id: ALL) {
        const auto it = special.find(id);
        const std::string want = it == special.end() ? rest : it->second;
        if (state(id) != want) {
            printf("  %s is %s, not %s (%s)\n", id, state(id).c_str(), want.c_str(), journal()[id].c_str());
        }
        REQUIRE(state(id) == want);
    }
}

static std::map<std::string, std::string> skipped(std::initializer_list<const char *> ids,
                                                  std::map<std::string, std::string> more = {}) {
    for (const char *id: ids) {
        more[id] = "skipped";
    }
    return more;
}

static void packets() {
    current = "packets";
    uint32_t words[64];
    const auto none = [](uint32_t, const uint32_t *, size_t, uint32_t) { return std::string(); };
    const auto fails = [&](size_t n) { return !pm4::walk(words, n, none).empty(); };
    memset(words, 0, sizeof(words));
    REQUIRE(fails(1));                                   // a zero would write a register
    words[0] = pm4::header(pm4::NOP, 10, 0);
    REQUIRE(!fails(11));
    REQUIRE(fails(10));                                  // longer than the list
    REQUIRE(fails(12));                                  // a zero after it
    words[0] = 0x80000000u;
    words[1] = 0xffff1000u;
    REQUIRE(!fails(2));                                  // the one-word fillers
    for (size_t before = 1; before <= 40; before++) {    // padding: always packets, always a multiple of 16 words
        uint32_t buffer[128] = {};
        pm4::Commands c;
        c.start(buffer, 128, before % 2 == 0);
        for (size_t i = 0; i < before; i++) {
            c.put(0x80000000u);
        }
        c.pad(16);
        REQUIRE(c.size() % 16 == 0 && c.size() >= before && c.size() < before + 32 && !c.overflow());
        REQUIRE(pm4::walk(buffer, c.size(), none).empty());
    }
    const auto refused = [&](std::function<void(pm4::Commands &)> make) {
        uint32_t buffer[64] = {};
        pm4::Commands c;
        c.start(buffer, 64, false);
        make(c);
        return !pm4::checkOwn(buffer, c.size()).empty();
    };
    REQUIRE(!refused([](pm4::Commands &c) { c.registers(pm4::PGM_LO, {1, 2}); c.clock(0x1000); c.label(0x1000, 1); }));
    REQUIRE(refused([](pm4::Commands &c) { c.registers(0x100, {1}); }));                  // a graphics register
    REQUIRE(refused([](pm4::Commands &c) { c.registers(0x24f, {1, 2, 3}); }));            // runs out of the range
    REQUIRE(refused([](pm4::Commands &c) { c.packet(0x28, {1, 2}); }));                   // another packet
    REQUIRE(refused([](pm4::Commands &c) { c.packet(pm4::DISPATCH_DIRECT, {1, 1, 1}); })); // too short
    REQUIRE(refused([](pm4::Commands &c) { c.packet(pm4::DISPATCH_DIRECT, {0, 1, 1, 1}); }));
    REQUIRE(refused([](pm4::Commands &c) { c.label(0, 1); }));                            // no address
    REQUIRE(refused([](pm4::Commands &c) { c.clock(0x1002); }));                          // not aligned
    uint32_t small[4];
    pm4::Commands c;
    c.start(small, 4, false);
    c.label(0x1000, 1);
    REQUIRE(c.overflow() && c.size() == 4);
}

// The runtime's own limits, without the lab around it.
static void runtime() {
    const auto empty = [](gpu::Gpu &g, std::string &error) {
        error.clear();
        g.begin();
        return g.run(error);
    };
    std::string error;
    {
        fresh("runtime");
        gpu::Gpu g;
        REQUIRE(g.open(error) && empty(g, error) && fake::submissions == 1);
        gpukernels::FillArgs args;
        error.clear();
        g.begin();
        g.dispatch(gpukernels::fill, args, 0);                                 // no groups
        REQUIRE(!g.run(error) && error.find("fill") != std::string::npos && fake::submissions == 1);
        g.begin();
        for (int i = 0; i < 600; i++) {                                        // more arguments than there is room for
            g.dispatch(gpukernels::fill, args, 1);
        }
        error.clear();
        REQUIRE(!g.run(error) && fake::submissions == 1);
        gpu::Options queue;
        queue.queue = true;
        g.begin(queue);                                                        // the queue is not open
        error.clear();
        REQUIRE(!g.run(error) && fake::submissions == 1);
        REQUIRE(empty(g, error) && fake::submissions == 2);                    // none of it harmed the next list
        g.close();
        REQUIRE(fake::memoryInUse() == 0);
    }
    {
        fresh("runtime-clock");
        fake::faults.noClock = true;
        gpu::Gpu g;
        REQUIRE(g.open(error) && !empty(g, error) && error.find("clock") != std::string::npos && !g.stuck());
        g.close();
    }
    {
        fresh("runtime-hang");
        fake::faults.hangAt = 2;
        gpu::Gpu g;
        REQUIRE(g.open(error) && empty(g, error) && !empty(g, error) && g.stuck() && fake::submissions == 2);
        for (int i = 0; i < 3; i++) {                                          // nothing more is ever sent
            REQUIRE(!empty(g, error) && fake::submissions == 2);
        }
        REQUIRE(!g.openQueue(error));
        g.close();
        REQUIRE(fake::memoryInUse() == 1);                                     // and its memory stays
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        return 2;
    }
    root = argv[1];
#ifdef LAB_FULL
    lab::percent = 1;
    fresh("full");
    REQUIRE(lab::run("full") == lab::End::Finished);
    expectOnly({}, "passed");
    REQUIRE(fake::problem.empty());
    printf("1080p: %s\n", journal()["job"].c_str());
#else
    const bool cleanOnly = argc > 2 && !strcmp(argv[2], "clean");
    packets();
    lab::percent = 5;
    gpu::Gpu::timeout = 0.3;
    if (!cleanOnly) {
        runtime();
    }

    fresh("clean");
    REQUIRE(lab::run("a") == lab::End::Finished);
    expectOnly({}, "passed");
    REQUIRE(fake::problem.empty());
    const int all = fake::submissions;
    REQUIRE(all > 60 && fake::queueSubmissions > 3 && fake::pictures > 60);
    std::string copy;
    REQUIRE(fs::readFile(fake::usb + "V7-GPULAB-results.txt", copy, 1 << 22) && copy == logText());
    REQUIRE(copy.find("finished: 16 passed, 0 failed, 0 closed the lab, 0 skipped") != std::string::npos);
    printf("clean run: %d lists of work (%d on the own queue), %d kernels run, %d pictures shown\n", all,
           fake::queueSubmissions, fake::dispatches, fake::pictures);
    if (cleanOnly) {
        printf("%s %d checks, %d failures (the clean run only)\n", failures ? "FAIL" : "PASS", checks, failures);
        return failures != 0;
    }
    fake::submissions = 0;
    REQUIRE(lab::run("a") == lab::End::Finished && fake::submissions == 0);   // nothing is done twice
    REQUIRE(lab::run("b") == lab::End::Finished && fake::submissions > 60);   // another build starts anew (the steps
    // with a second thread make a different number of pictures each time, so the totals differ)
    REQUIRE(fake::memoryInUse() == 0);                                        // a clean run gives everything back

    // nothing may be sent when the driver's default state is not a list of packets
    for (int s: {1, 2}) {
        fresh(s == 1 ? "state-zero" : "state-long");
        fake::faults.state = s;
        REQUIRE(lab::run("a") == lab::End::Finished && fake::submissions == 0);
        expectOnly({{"driver", "passed"}, {"memory", "failed"}}, "skipped");
    }
    fresh("pro");
    fake::faults.pro = true;
    REQUIRE(lab::run("a") == lab::End::Finished && fake::submissions == 0);
    expectOnly({{"driver", "passed"}, {"memory", "failed"}}, "skipped");

    // Its functions only exist after the module was loaded. Without it nothing is tried.
    fresh("no-driver");
    fake::faults.noDriver = true;
    REQUIRE(lab::run("a") == lab::End::Finished && fake::submissions == 0 && fake::memoryInUse() == 0);
    expectOnly({{"driver", "failed"}}, "skipped");
    REQUIRE(journal()["driver"].find("0x80020002") != std::string::npos);

    fresh("no-queue-functions");
    fake::faults.noQueueFunctions = true;
    REQUIRE(lab::run("a") == lab::End::Finished);
    expectOnly(skipped({"piglet-queue"}, {{"queue", "failed"}}), "passed");

    fresh("no-clock");
    fake::faults.noClock = true;
    lab::run("a");
    expectOnly({{"driver", "passed"}, {"memory", "passed"}, {"label", "failed"}}, "skipped");

    fresh("refused");
    fake::faults.submitErrorAt = 1;
    REQUIRE(lab::run("a") == lab::End::Finished);   // not a hang
    expectOnly({{"driver", "passed"}, {"memory", "passed"}, {"label", "failed"}}, "skipped");
    REQUIRE(logText().find("0x80d11000") != std::string::npos);

    // one wrong bit in one kernel's result is found, and everything that needs it is left out
    const std::map<std::string, std::map<std::string, std::string>> wrong = {
            {"fill", skipped({"copy", "caches", "halve", "search", "between", "job", "sustained", "no-state", "queue",
                              "piglet", "piglet-thread", "piglet-queue"}, {{"fill", "failed"}})},
            {"copy16", skipped({"job", "sustained", "queue", "piglet", "piglet-thread", "piglet-queue"},
                               {{"copy", "failed"}, {"caches", "failed"}})},
            {"halve", skipped({"job", "sustained", "queue", "piglet", "piglet-thread", "piglet-queue"},
                              {{"halve", "failed"}})},
            {"search", skipped({"job", "sustained", "queue", "piglet", "piglet-thread", "piglet-queue"},
                               {{"search", "failed"}})},
            {"between", skipped({"job", "sustained", "queue", "piglet", "piglet-thread", "piglet-queue"},
                                {{"between", "failed"}})},
    };
    for (const auto &w: wrong) {
        fresh(("wrong-" + w.first).c_str());
        fake::faults.wrongKernel = w.first;
        REQUIRE(lab::run("a") == lab::End::Finished);
        expectOnly(w.second, "passed");
    }
    // the same in one kernel of the whole chain: 7 = the last search, 8-10 = the planes of the picture
    for (int n = 7; n <= 10; n++) {
        fresh(("chain-" + std::to_string(n)).c_str());
        fake::faults.wrongDispatch = n;
        REQUIRE(lab::run("a") == lab::End::Finished);
        expectOnly(skipped({"sustained", "queue", "piglet", "piglet-thread", "piglet-queue"}, {{"job", "failed"}}),
                   "passed");
        const std::string why = n == 7 ? "the vectors differ" : "plane " + std::to_string(n - 8) + " differs";
        REQUIRE(journal()["job"].find(why) != std::string::npos);
    }
    fresh("outside");
    fake::faults.writeOutside = true;
    lab::run("a");
    REQUIRE(state("fill") == "failed" && journal()["fill"].find("outside of the result") != std::string::npos);

    // Work that never ends: the run stops, nothing more is sent, the later steps stay open; the next start goes on.
    for (int part: {1, 2, 3, 4}) {
        fresh(("hang-" + std::to_string(part)).c_str());
        fake::faults.hangAt = part == 1 ? 1 : all * part / 5;
        REQUIRE(lab::run("a") == lab::End::RestartConsole);
        REQUIRE(fake::submissions == fake::faults.hangAt);   // none after it
        REQUIRE(fake::memoryInUse() == 3);                   // and its memory stays: the GPU may still use it
        std::string failedStep;
        bool later = false, open = true;
        for (const char *id: ALL) {
            if (state(id) == "failed") {
                REQUIRE(failedStep.empty());
                failedStep = id;
                later = true;
            } else if (later) {
                open = open && state(id) == "waiting";
            } else {
                REQUIRE(state(id) == "passed");
            }
        }
        REQUIRE(!failedStep.empty() && open);
        REQUIRE(logText().find("Restart the console") != std::string::npos);
        fake::reset();   // the console was restarted: the driver is not loaded in the new process
        REQUIRE(lab::run("a") == lab::End::Finished);
        REQUIRE(fake::problem.empty());
        REQUIRE(state(failedStep) == "failed");              // not tried again
        for (const char *id: ALL) {
            REQUIRE(state(id) != "waiting" && state(id) != "running");
        }
        printf("work that never ends at list %d (%s): the rest went on after the restart\n",
               part == 1 ? 1 : all * part / 5, failedStep.c_str());
    }

    // A crash: in its own process. The step is marked at the next start, the others go on.
    for (int part: {1, 2, 3, 4}) {
        fresh(("crash-" + std::to_string(part)).c_str());
        const int where = part == 1 ? 1 : all * part / 5;
        fflush(stdout);
        const pid_t child = fork();
        if (child == 0) {
            fake::faults.exitAt = where;
            lab::run("a");
            _exit(0);   // it did not crash
        }
        int status = 0;
        waitpid(child, &status, 0);
        REQUIRE(WIFEXITED(status) && WEXITSTATUS(status) == 9);
        std::string crashed;
        for (const char *id: ALL) {
            if (state(id) == "running") {
                crashed = id;
            }
        }
        REQUIRE(!crashed.empty());
        REQUIRE(lab::run("a") == lab::End::Finished);
        REQUIRE(fake::problem.empty());
        REQUIRE(state(crashed) == "crashed");
        REQUIRE(logText().find(crashed + ": closed the lab") != std::string::npos);
        for (const char *id: ALL) {
            REQUIRE(state(id) != "waiting" && state(id) != "running");
        }
        printf("a crash at list %d (%s): marked, the rest went on\n", where, crashed.c_str());
    }

    fresh("no-queue");
    fake::faults.noQueue = true;
    REQUIRE(lab::run("a") == lab::End::Finished);
    expectOnly(skipped({"piglet-queue"}, {{"queue", "failed"}}), "passed");

    fresh("no-window");
    fake::faults.noWindow = true;
    REQUIRE(lab::run("a") == lab::End::Finished);
    expectOnly(skipped({"piglet-thread", "piglet-queue"}, {{"piglet", "failed"}}), "passed");

    fresh("draw");
    fake::faults.drawErrorAt = 20;   // while the work runs beside it
    REQUIRE(lab::run("a") == lab::End::Finished);
    expectOnly(skipped({"piglet-thread", "piglet-queue"}, {{"piglet", "failed"}}), "passed");
    REQUIRE(journal()["piglet"].find("the pixels are wrong") != std::string::npos);

    // no drive: the results stay in the data folder
    fresh("no-usb");
    fake::usb.clear();
    REQUIRE(lab::run("a") == lab::End::Finished);
    expectOnly({}, "passed");
#endif
    printf("%s %d checks, %d failures (simulated GPU on the PC; no PS4 result)\n", failures ? "FAIL" : "PASS", checks,
           failures);
    return failures != 0;
}
