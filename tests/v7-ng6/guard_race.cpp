// Function-local statics that several threads need at the same moment, with the PS4 SDK's own __cxa_guard object.
// "stub": thread IDs as the SDK's syscall() gives them (always -1). "fixed": those of src/platform/thread_id.cpp.
// Nothing else differs. Exit code 0: one initialization and every thread saw the finished value; a signal: aborted.
#include <pthread.h>
#include <unistd.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../../src/platform/thread_id.h"

static bool fixed;
static int initMicros;
static std::atomic<int> made{0}, wrong{0};
static pthread_barrier_t together;

extern "C" long sdk_syscall(long number, ...) { return fixed && number == 20 ? (long) threads::id() : -1; }

extern "C" void abort_message(const char *format, ...) {
    va_list a;
    va_start(a, format);
    vfprintf(stderr, format, a);
    va_end(a);
    fputc('\n', stderr);
    abort();
}

struct Value {
    int v = 0;
    Value() {
        if (initMicros > 0) usleep(initMicros);
        made++;
        v = 7;
    }
};

template<int N> const Value &value() {
    static const Value all;
    return all;
}

static void *enter(void *) {
    pthread_barrier_wait(&together);
    if (value<0>().v != 7) wrong++;
    if (value<1>().v != 7) wrong++;
    return nullptr;
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    fixed = !strcmp(argv[1], "fixed");
    initMicros = atoi(argv[2]);
    const int n = atoi(argv[3]);
    if (n < 1 || n > 16) return 2;
    pthread_t t[16];
    pthread_barrier_init(&together, nullptr, n);
    for (int i = 0; i < n; i++) if (pthread_create(&t[i], nullptr, enter, nullptr) != 0) return 2;
    for (int i = 0; i < n; i++) pthread_join(t[i], nullptr);
    return made == 2 && wrong == 0 ? 0 : 1;
}
