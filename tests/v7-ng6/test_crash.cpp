// Real crashes for check_crash.sh: each leaves a lifecycle record that read_crash.py must explain.
#include <pthread.h>
#include <sys/mman.h>
#include <sys/resource.h>

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "../../src/platform/log.h"
#include "../../src/platform/termination.h"
#include "../../src/platform/thread_id.h"

namespace diag { void writef(Level, const char *, const char *, ...) {} }
extern "C" [[noreturn]] void v7_assert_fail(const char *, const char *, int, const char *);

static std::atomic<int> sink{0};

__attribute__((noinline)) void innerAbort() { sink++; abort(); }
__attribute__((noinline)) void outerAbort() { innerAbort(); sink++; }
__attribute__((noinline)) void failedCheck() { v7_assert_fail("queue->count <= queue->limit_of_this_long_expression", "/home/somebody/secret/queue.c", 321, "queue_add"); }
__attribute__((noinline)) void badWrite() { int *volatile p = nullptr; *p = 1; sink++; }
__attribute__((noinline)) void outerWrite() { badWrite(); sink++; }

static std::string mode;

static void *run(void *) {
    exitflow::step(exitflow::Step::WorkerStart);
    if (mode == "abort" || mode == "shallow") outerAbort();
    if (mode == "assert") failedCheck();
    if (mode == "segv") outerWrite();
    return nullptr;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    mode = argv[1];
    rlimit none{0, 0};
    setrlimit(RLIMIT_CORE, &none);
    exitflow::initialize(argv[2]);
    exitflow::step(exitflow::Step::PoolCreate);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    if (mode == "shallow") {   // right above this stack there is no memory: the scan runs into it
        const size_t size = 256 * 1024, page = 4096;
        char *m = (char *) mmap(nullptr, size + page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (m == MAP_FAILED || mprotect(m + size, page, PROT_NONE) != 0) return 3;
        pthread_attr_setstack(&attr, m, size);
    }
    pthread_t t;
    if (pthread_create(&t, &attr, run, nullptr) != 0) return 4;
    pthread_join(t, nullptr);
    return 5;
}
