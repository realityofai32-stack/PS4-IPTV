// Exercise the actual auxiliary process routing and cutoff with simulated audio.
#include "../gpu-lab/fake_gpu.h"
#include "../gpu-lab/platform.h"
#include "../../src/platform/audio_probe.h"
#include "../../src/platform/fs.h"

#include <cassert>
#include <cstdio>
#include <sys/wait.h>
#include <unistd.h>

extern int v7_gpu_recovery_main();
bool stalled = false;
unsigned calls = 0;

namespace audioprobe {
    bool validFormat(unsigned id) { return id == 7; }

    Result run(unsigned id, const std::function<bool(const std::string &)> &trace) {
        assert(id == 7);
        ++calls;
        assert(trace("BEFORE synthetic native close"));
        while (stalled) platform::sleep(20000);
        assert(trace("AFTER synthetic native close"));
        return {true, "40/40 buffers accepted, reported output 2"};
    }
}

void setup(const std::string &base, const char *name, const char *arg) {
    fake::reset();
    fake::data = base + "/" + name + "/data/";
    fake::usb = base + "/" + name + "/usb/";
    assert(fs::ensureDir(fake::data) && fs::ensureDir(fake::usb));
    assert(fs::writeFileAtomic(fake::usb + "V7-NG4-AUDIO-FORMAT.txt", arg));
}

std::string report() {
    std::string body;
    assert(fs::readFile(fake::usb + "V7-GPU-" LAB_BUILD "-results.txt", body, 65536));
    return body;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    setup(argv[1], "invalid", "9\n");
    assert(v7_gpu_recovery_main() == 0 && fake::submissions == 0 && calls == 0);
    assert(report().find("Audio request must contain one format") != std::string::npos);

    setup(argv[1], "complete", "7\r\n");
    assert(v7_gpu_recovery_main() == 0 && fake::submissions == 0 && calls == 1);
    assert(report().find("AUDIO PASS") != std::string::npos);
    assert(v7_gpu_recovery_main() == 0 && calls == 1);
    assert(report().find("Audio recovery: format 7, passed") != std::string::npos);

    setup(argv[1], "blocked", "7\n");
    const pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        stalled = true;
        _exit(v7_gpu_recovery_main());
    }
    int status = 0;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 124);
    assert(report().find("BEFORE synthetic native close") != std::string::npos);
    assert(report().find("AFTER synthetic native close") == std::string::npos);
    assert(report().find("AUDIO TIMED OUT.") != std::string::npos);
    assert(v7_gpu_recovery_main() == 0 && fake::submissions == 0 && calls == 1);
    assert(report().find("Audio recovery: format 7, timed-out") != std::string::npos);
    puts("PASS isolated audio completion, malformed request, blocking operation, hard cutoff and recovery");
}
