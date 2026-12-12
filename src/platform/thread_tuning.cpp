#include "thread_tuning.h"

#ifdef __PS4__
#include <cstdint>
#include <cstdio>
#include <orbis/libkernel.h>

#include "system_module.h"
#elif defined(__linux__)
#include <cerrno>
#include <cstdlib>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace threads {

#ifdef __PS4__
    namespace {

        // Not linked: no program that is known to have started on a console uses them, and priorities are not worth
        // the risk that V7 does not start (system_module.h). Without one of them every thread keeps its priority.
        struct Functions {
            decltype(&scePthreadSelf) self = nullptr;
            decltype(&scePthreadGetprio) get = nullptr;
            decltype(&scePthreadSetprio) set = nullptr;
            decltype(&scePthreadGetaffinity) affinity = nullptr;
        };

        const Functions &functions() {
            static const Functions all = [] {   // once, also when several threads ask at the same time
                Functions f;
                const int kernel = sysmodule::handle("libkernel");
                f.self = sysmodule::find<decltype(f.self)>(kernel, "scePthreadSelf");
                f.get = sysmodule::find<decltype(f.get)>(kernel, "scePthreadGetprio");
                f.set = sysmodule::find<decltype(f.set)>(kernel, "scePthreadSetprio");
                f.affinity = sysmodule::find<decltype(f.affinity)>(kernel, "scePthreadGetaffinity");
                return f;
            }();
            return all;
        }
    }

    void prepare() { functions(); }

    bool background(int priority) {
        const Functions &f = functions();
        return f.self != nullptr && f.set != nullptr && f.set(f.self(), priority) == 0;
    }

    std::string describe() {
        const Functions &f = functions();
        if (f.self == nullptr || f.get == nullptr || f.affinity == nullptr) {
            return std::string("priorities not available") + (f.set != nullptr ? " to read" : "");
        }
        int32_t priority = -1;
        uint64_t mask = 0;
        f.get(f.self(), &priority);
        f.affinity(f.self(), &mask);
        char text[64];
        snprintf(text, sizeof(text), "priority %d, processors 0x%llx", (int) priority, (unsigned long long) mask);
        return text;
    }

    int current() {
        const Functions &f = functions();
        int32_t priority = -1;
        if (f.self == nullptr || f.get == nullptr || f.get(f.self(), &priority) != 0) {
            return -1;
        }
        return (int) priority;
    }

    bool setCurrent(int priority) {
        const Functions &f = functions();
        return priority >= 256 && priority <= 767 && f.self != nullptr && f.set != nullptr
               && f.set(f.self(), priority) == 0;
    }

    Prompt::Prompt(bool on) {
        const Functions &f = functions();
        int32_t priority = -1;
        if (!on || f.self == nullptr || f.get == nullptr || f.set == nullptr || f.get(f.self(), &priority) != 0
            || priority <= DEFAULT) {
            return;
        }
        if (f.set(f.self(), DEFAULT) == 0) {
            old = priority;
        }
    }

    Prompt::~Prompt() {
        if (old >= 0) {
            const Functions &f = functions();
            f.set(f.self(), old);
        }
    }
#elif defined(__linux__)
    void prepare() {}

    // Tests of the console's presentation on a PC (V7_PC_PRIORITIES=1) lower such threads as the console does; otherwise
    // nothing changes.
    bool background(int priority) {
        static const bool wanted = getenv("V7_PC_PRIORITIES") != nullptr;
        return wanted && setpriority(PRIO_PROCESS, (id_t) syscall(SYS_gettid), priority >= WORKER ? 12 : 8) == 0;
    }

    std::string describe() { return "-"; }

    int current() { return -1; }

    bool setCurrent(int) { return false; }

    Prompt::Prompt(bool on) {
        static const bool wanted = getenv("V7_PC_PRIORITIES") != nullptr;
        const id_t self = (id_t) syscall(SYS_gettid);
        errno = 0;
        const int nice = getpriority(PRIO_PROCESS, self);
        if (on && wanted && errno == 0 && nice > 0 && setpriority(PRIO_PROCESS, self, 0) == 0) {
            old = nice;
        }
    }

    Prompt::~Prompt() {
        if (old >= 0) {
            setpriority(PRIO_PROCESS, (id_t) syscall(SYS_gettid), old);
        }
    }
#else
    void prepare() {}

    bool background(int) { return false; }

    std::string describe() { return "-"; }

    int current() { return -1; }

    bool setCurrent(int) { return false; }

    Prompt::Prompt(bool) {}

    Prompt::~Prompt() {}
#endif
}
