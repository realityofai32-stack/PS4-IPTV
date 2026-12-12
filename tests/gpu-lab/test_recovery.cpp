// SPDX-License-Identifier: GPL-3.0-only
// Exercise the recovery executable with CPU-simulated PM4 and injected failures.
#include "fake_gpu.h"
#include "gpu.h"
#include "../../src/platform/fs.h"

#include <cstdio>
#include <cstdlib>
#include <sys/wait.h>
#include <unistd.h>

extern int v7_gpu_recovery_main();

static void require(bool condition, const char *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s (%s)\n", message, fake::problem.c_str());
        exit(1);
    }
}

static void setup(const std::string &base, const char *test) {
    fake::reset();
    fake::data = base + "/" + test + "/data/";
    fake::usb = base + "/" + test + "/usb/";
    require(fs::ensureDir(fake::data) && fs::ensureDir(fake::usb), "fixture directories");
}

static std::string log() {
    std::string text;
    require(fs::readFile(fake::usb + "V7-GPU-" LAB_BUILD "-results.txt", text, 65536), "USB log");
    return text;
}

static void expect(const char *message) {
    require(log().find(message) != std::string::npos, message);
}

int main(int argc, char **argv) {
    require(argc == 2, "test directory");
    gpu::Gpu::timeout = 0.02;

    setup(argv[1], "pass");
    require(v7_gpu_recovery_main() == 0 && fake::problem.empty(), "normal boot probe");
    require(fake::submissions == 39 && fake::dispatches == 109 && fake::memoryInUse() == 0, "bounded submissions and cleanup");
    expect("AFTER stage bootstrap PASS: 128 values and 64 guard words matched");
    expect("AFTER stage garlic PASS: 13 inputs matched all 2721600 luma output bytes each");
    expect("AFTER stage onion PASS: 13 inputs matched all 2721600 luma output bytes each");
    expect("AFTER stage motion PASS: 8040 vectors and 3110400 YUV bytes matched at each end");
    expect("RESULT PASS: 6 passed, 0 failed, 0 skipped");
    v7_gpu_recovery_main();
    expect("Exporting earlier pass");
    require(fake::submissions == 39, "finished probe is not reissued");

    setup(argv[1], "bad-write");
    fake::faults.writeOutside = true;
    v7_gpu_recovery_main();
    expect("AFTER validate fill FAIL");
    require(fake::submissions == 3 && fake::memoryInUse() == 0, "wrong guard stops the next fill and cleans up");

    setup(argv[1], "bad-video");
    fake::faults.wrongKernel = "halve";
    v7_gpu_recovery_main();
    expect("AFTER stage garlic FAIL: half byte 0");
    expect("AFTER stage onion FAIL: half byte 0");
    expect("stage motion SKIPPED");
    require(fake::submissions == 8 && fake::memoryInUse() == 0, "positioned stage failure and cleanup");

    setup(argv[1], "video-hang");
    fake::faults.hangAt = 8;
    v7_gpu_recovery_main();
    expect("AFTER fence wait TIMEOUT");
    expect("stage onion SKIPPED");
    require(fake::submissions == 8 && fake::memoryInUse() == 2, "timeout retains both GPU mappings");

    setup(argv[1], "hang");
    fake::faults.hangAt = 2;
    v7_gpu_recovery_main();
    expect("AFTER fence wait TIMEOUT");
    require(fake::submissions == 2 && fake::memoryInUse() == 1, "timeout retains mappings and stops the sequence");
    v7_gpu_recovery_main();
    require(fake::submissions == 2, "timed-out probe is not reissued");

    setup(argv[1], "crash");
    fake::faults.exitAt = 2;
    const pid_t child = fork();
    require(child >= 0, "fork");
    if (child == 0) {
        _exit(v7_gpu_recovery_main());
    }
    int status;
    require(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 9, "injected process exit");
    expect("BEFORE GnmSubmitCommandBuffers");
    fake::reset();
    v7_gpu_recovery_main();
    expect("bootstrap: crashed");
    expect("Exporting earlier interrupted run");
    require(fake::submissions == 0, "crashed probe is not reissued");
    printf("PASS GPU recovery PM4 simulation, numeric readback, guard corruption, timeout and crash recovery\n");
}
