// SPDX-License-Identifier: GPL-3.0-only
// Headless compute and video probe. One command list at a time, with a durable record
// before the first native call and on both sides of each critical operation.

#include "gpu.h"
#include "reference.h"
#include "video_probe.h"
#include "../../src/app/console_test.h"
#include "../../src/platform/fs.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <iterator>
#include <unistd.h>

#ifdef V7_LAB_AUDIO
#include "../../src/platform/audio_probe.h"
#include <atomic>
#include <pthread.h>
#endif

extern "C" {
    // Exercise the initialized-data path that the sealed NG3 SELF lost.
    [[gnu::section(".data.v7_gpu_cookie")]] volatile uint32_t v7_gpu_data_cookie = 0x76374750u;
}

namespace {
    constexpr char logName[] = "V7-GPU-" LAB_BUILD "-results.txt";
    constexpr char stateName[] = "recovery-" LAB_BUILD "-journal.txt";
    constexpr const char *steps[] = {"bootstrap", "clock", "garlic", "onion", "motion", "cleanup"};
    std::string usbLog;

    bool append(const std::string &path, const char *line, size_t bytes) {
        const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0666);
        if (fd < 0) {
            return false;
        }
        const bool ok = write(fd, line, bytes) == static_cast<ssize_t>(bytes) && fsync(fd) == 0;
        return close(fd) == 0 && ok;
    }

    // Simple arithmetic on one workgroup. The second submission uses different
    // arguments and the same virtual addresses to exercise cache visibility.
    bool verifyFill(gpu::Gpu &gpu, uint32_t seed, std::string &error) {
        constexpr unsigned words = 64, guard = 16;
        constexpr uint32_t sentinel = 0x5a5a5a5au;
        auto *const result = gpu.scratch();
        for (unsigned i = 0; i < words + 2 * guard; ++i) {
            result[i] = sentinel;
        }
        gpukernels::FillArgs args{};
        args.out = reinterpret_cast<uintptr_t>(result + guard);
        args.n = words;
        args.seed = seed;
        platform::trace("BEFORE prepare and dispatch fill seed=%08x output=0x%llx", seed,
                        static_cast<unsigned long long>(args.out));
        gpu.begin();
        gpu.dispatch(gpukernels::fill, args, 1);
        if (!gpu.run(error)) {
            return false;
        }
        platform::trace("AFTER dispatch fill");
        if (!platform::trace("BEFORE validate fill result and guard words")) {
            error = "could not save the readback boundary";
            return false;
        }
        uint32_t expected[words];
        reference::fill(expected, words, seed);
        const volatile uint32_t *const mapped = result;
        for (unsigned i = 0; i < words + 2 * guard; ++i) {
            const uint32_t want = i >= guard && i < guard + words ? expected[i - guard] : sentinel;
            const uint32_t got = mapped[i];
            if (got != want) {
                char message[128];
                snprintf(message, sizeof(message), "fill word %u: got 0x%08x, expected 0x%08x", i, got, want);
                error = message;
                platform::trace("AFTER validate fill FAIL %s", message);
                return false;
            }
        }
        return platform::trace("AFTER validate fill PASS %u values and %u guards", words, 2 * guard);
    }

    bool compute(gpu::Gpu &gpu, std::string &error) {
        std::string driver;
        if (!platform::openDriver(driver, error)) {
            return false;
        }
        if (!platform::trace("Driver ready: %s", driver.c_str()) || !gpu.open(error)) {
            return false;
        }
        platform::trace("BEFORE empty command list");
        gpu.begin();
        if (!gpu.run(error)) {
            return false;
        }
        platform::trace("AFTER empty command list PASS");
        platform::trace("BEFORE one workgroup running s_endpgm");
        gpu.begin();
        gpu.dispatchEnd();
        if (!gpu.run(error)) {
            return false;
        }
        platform::trace("AFTER one workgroup running s_endpgm PASS");
        return verifyFill(gpu, 0x01234567u, error) && verifyFill(gpu, 0xfedcba98u, error);
    }

    bool exportLastLog() {
        std::string log;
        if (!fs::readFile(platform::dataDir() + logName, log, 256 * 1024)) {
            return false;
        }
        for (const auto &dir: platform::usbDrives()) {
            if (fs::writeFileAtomic(dir + logName, log)) {
                return true;
            }
        }
        return false;
    }

#ifdef V7_LAB_AUDIO
    const char *const audioRequest = "V7-NG4-AUDIO-FORMAT.txt";

    std::string runAudio(std::string selection) {
        const auto end = selection.find_last_not_of(" \t\r\n");
        if (end != std::string::npos) selection.resize(end + 1);
        const unsigned id = selection.size() == 1 && selection[0] >= '0' && selection[0] <= '9' ? selection[0] - '0' : 0;
        if (!audioprobe::validFormat(id)) return "Audio request must contain one format number: 1, 2, 4, 5, 6 or 7";
        const std::string path = platform::dataDir() + "audio-" LAB_BUILD "-" + std::to_string(id) + "-journal.txt";
        using consoletest::State;
        consoletest::Journal journal(path, LAB_BUILD, {"audio"});
        if (fs::exists(path) || fs::exists(path + ".bak")) {
            if (!journal.load(true)) return "Previous audio status unreadable";
            platform::trace("Audio recovery: format %u, %s: %s. No port opened on this launch", id,
                            consoletest::stateName(journal.state("audio")), journal.detail("audio").c_str());
            return "Exporting previous audio probe";
        }
        if (!journal.begin("audio") || !platform::trace("BEFORE isolated AudioOut format=%u, 8 s watchdog", id)) {
            return "Could not persist the audio start marker";
        }
        struct Work {
            unsigned id;
            std::atomic<bool> done{false};
            audioprobe::Result result;
        } work{id, false, {}};
        pthread_t thread{};
        if (pthread_create(&thread, nullptr, [](void *raw) -> void * {
            auto &w = *static_cast<Work *>(raw);
            try {
                w.result = audioprobe::run(w.id, [](const std::string &line) { return platform::trace("%s", line.c_str()); });
            } catch (...) {
                w.result = {false, "exception in audio worker"};
            }
            w.done.store(true, std::memory_order_release);
            return nullptr;
        }, &work) != 0) {
            journal.finish("audio", State::Failed, "failed to create audio worker");
            return "Failed to create audio worker";
        }
        const double deadline = platform::seconds() + 8;
        while (!work.done.load(std::memory_order_acquire) && platform::seconds() < deadline) {
            platform::sleep(10000);
        }
        if (!work.done.load(std::memory_order_acquire)) {
            platform::trace("AUDIO TIMED OUT. Last unmatched BEFORE identifies the operation. Exiting the lab process.");
            journal.finish("audio", State::TimedOut, "eight-second watchdog expired");
            // Do not join, cancel, close the port again, or run teardown while the SDK might still own it.
            _exit(124);
        }
        platform::trace("BEFORE join audio worker");
        const int joined = pthread_join(thread, nullptr);
        platform::trace("AFTER join audio worker rc=%d", joined);
        const bool passed = joined == 0 && work.result.passed;
        const std::string detail = work.result.detail;
        platform::trace("AUDIO %s %s", passed ? "PASS" : "FAILED", detail.c_str());
        if (!journal.finish("audio", passed ? State::Passed : State::Failed, detail)) return "Audio result could not be saved";
        return passed ? "Isolated audio probe completed" : "Isolated audio probe failed";
    }
#endif

    template<typename Probe>
    bool measure(consoletest::Journal &journal, const char *id, Probe probe) {
        using consoletest::State;
        if (journal.count(State::Running) || !journal.begin(id) || !platform::trace("BEFORE stage %s", id)) return false;
        std::string text;
        const bool passed = probe(text);
        if (text.empty()) text = passed ? "completed" : "diagnostic boundary or operation failed";
        platform::trace("AFTER stage %s %s: %s", id, passed ? "PASS" : "FAIL", text.c_str());
        return journal.finish(id, passed ? State::Passed : State::Failed, text) && passed;
    }

    bool skip(consoletest::Journal &journal, const char *id, const char *why) {
        return journal.finish(id, consoletest::State::Skipped, why) && platform::trace("stage %s SKIPPED: %s", id, why);
    }

    std::string run() {
        using consoletest::State;
        const std::string journalPath = platform::dataDir() + stateName;
        consoletest::Journal journal(journalPath, LAB_BUILD, {std::begin(steps), std::end(steps)});
        if (fs::exists(journalPath) || fs::exists(journalPath + ".bak")) {
            const bool loaded = journal.load();
            platform::trace("Recovery launch: previous report %s. GPU work was not started on this launch.",
                            loaded ? "found" : "unreadable");
            if (!loaded) return "Previous state unreadable";
            for (const char *id: steps) {
                platform::trace("  %s: %s", id, consoletest::stateName(journal.state(id)));
            }
            if (journal.count(State::Crashed)) return "Exporting earlier interrupted run";
            if (journal.count(State::Failed)) return "Exporting earlier failed run";
            return journal.count(State::Passed) == static_cast<int>(std::size(steps))
                    ? "Exporting earlier pass" : "Exporting earlier incomplete run";
        }

        gpu::Gpu gpu;
        const bool boot = measure(journal, "bootstrap", [&](std::string &text) {
            if (!platform::trace("BEFORE query model and firmware")) return false;
            const std::string system = platform::system();
            platform::trace("AFTER query model and firmware: %s", system.c_str());
            if (platform::proConsole()) {
                text = "This checkpoint targets the base PS4";
                return false;
            }
            if (!compute(gpu, text)) return false;
            text = "128 values and 64 guard words matched";
            return true;
        });
        bool clock = false;
        if (boot) {
            clock = measure(journal, "clock", [&](std::string &text) {
                if (!gpu.calibrate(text)) return false;
                text = std::to_string(gpu.clock() / 1e6) + " MHz (measured against the CPU monotonic clock)";
                return true;
            });
        } else {
            skip(journal, "clock", "bootstrap did not pass");
        }
        auto transfer = [&](const char *id, bool garlic) {
            if (!clock || gpu.stuck()) {
                skip(journal, id, "GPU timing or command completion could not be established");
                return false;
            }
            return measure(journal, id, [&](std::string &text) { return gpuprobe::transfers(gpu, garlic, text); });
        };
        transfer("garlic", true);
        const bool onion = transfer("onion", false);
        if (onion) {
            measure(journal, "motion", [&](std::string &text) { return gpuprobe::motion(gpu, text); });
        } else {
            skip(journal, "motion", "Onion transfer and readback did not pass");
        }
        if (gpu.stuck()) {
            platform::trace("GPU completion uncertain. Mappings retained. Restart the PS4.");
            skip(journal, "cleanup", "GPU completion uncertain");
        } else {
            bool attempted = false;
            measure(journal, "cleanup", [&](std::string &text) {
                attempted = true;
                const bool cleaned = gpu.close();
                text = cleaned ? "GPU control mapping released" : "GPU control mapping cleanup failed";
                return cleaned;
            });
            if (!attempted) gpu.close();
        }
        const int passed = journal.count(State::Passed), failed = journal.count(State::Failed),
                  skipped = journal.count(State::Skipped);
        platform::trace("RESULT %s: %d passed, %d failed, %d skipped", passed == static_cast<int>(std::size(steps))
                        ? "PASS" : "INCOMPLETE", passed, failed, skipped);
        if (gpu.stuck()) return "GPU did not finish. Restart the PS4";
        return std::to_string(passed) + "/" + std::to_string(std::size(steps)) + " stages passed";
    }
}

bool platform::trace(const char *format, ...) {
    char line[384];
    const int prefix = snprintf(line, sizeof(line), "%9.3f  ", seconds());
    va_list args;
    va_start(args, format);
    const int bytes = vsnprintf(line + prefix, sizeof(line) - prefix, format, args);
    va_end(args);
    if (bytes < 0) {
        return false;
    }
    size_t length = strlen(line);
    if (length >= sizeof(line) - 1) {
        --length;
    }
    line[length++] = '\n';
    const bool saved = append(dataDir() + logName, line, length);
    if (!usbLog.empty()) {
        append(usbLog, line, length);
    }
    return saved;
}

int main() {
    platform::breadcrumb("V7 GPU recovery " LAB_BUILD ": entered main\n");
    usbLog.clear();
    std::string result = "Could not save startup trace";
    if (platform::trace("=== V7 GPU %s (%s) entered main, initialized-data cookie=%08x", LAB_BUILD,
                        LAB_VERSION, v7_gpu_data_cookie)) {
        for (const auto &dir: platform::usbDrives()) {
            if (append(dir + logName, "", 0)) {
                usbLog = dir + logName;
                break;
            }
        }
        if (v7_gpu_data_cookie == 0x76374750u) {
#ifdef V7_LAB_AUDIO
            std::string selection;
            bool audio = false;
            for (const auto &dir: platform::usbDrives()) {
                const std::string path = dir + audioRequest;
                if (fs::exists(path)) {
                    // A malformed request cannot route us into a different native test.
                    fs::readFile(path, selection, 24);
                    audio = true;
                    break;
                }
            }
            result = audio ? runAudio(selection) : run();
#else
            result = run();
#endif
        } else {
            platform::trace("FAIL initialized data cookie; no GPU commands submitted");
            result = "Startup data check failed";
        }
    }
    const bool exported = exportLastLog();
    platform::trace("%s. %s. Returning to the PS4 Home screen.", result.c_str(),
                    exported ? "USB report saved" : "USB export unavailable");
    platform::trace("BEFORE result notification");
    const bool notified = platform::notify("V7 GPU " LAB_VERSION ": " + result + (exported ? ". USB report saved." : "."));
    platform::trace("AFTER result notification: %s", notified ? "requested" : "unavailable");
    platform::exitToMenu();
    exportLastLog(); // LoadExec can return on an error.
    return 0;
}
