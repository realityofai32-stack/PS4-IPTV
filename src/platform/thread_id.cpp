#include "thread_id.h"

#include <atomic>

#ifdef __PS4__
#include <cerrno>
#endif

namespace threads {

    namespace {
        // Both start as constants: a guarded static here would call itself through __cxa_guard_acquire.
        std::atomic<uint32_t> last{0};
        thread_local uint32_t mine = 0;
    }

    uint32_t id() {
        if (mine == 0) {
            mine = last.fetch_add(1, std::memory_order_relaxed) + 1;
        }
        return mine;
    }
}

#ifdef __PS4__
// The C++ runtime of the PS4 SDK (libc++abi's __cxa_guard_acquire) tells threads apart with syscall(SYS_gettid), but
// the SDK's syscall() does nothing and returns -1 for everybody. Two threads that need the same function-local static
// for the first time then look like one thread that needs it twice, and the runtime ends the app with abort()
// ("__cxa_guard_acquire detected recursive initialization"). The five processing threads did exactly that when they
// started. This definition is linked instead of the SDK's (tests/v7-ng6/check_guard.sh; verify_guard.py checks the
// packaged program). Nothing else in the program calls syscall(): everything but this one number still fails as before.
extern "C" long syscall(long number, ...) {
    constexpr long GETTID = 20;   // the SDK defines SYS_gettid as FreeBSD's SYS_getpid
    if (number == GETTID) {
        return (long) threads::id();
    }
    errno = ENOSYS;
    return -1;
}
#endif
