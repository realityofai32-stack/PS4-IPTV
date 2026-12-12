/* NG28-FIX1 (docs/ng28fix1/PERFORMANCE.md): a CPU load of a given duty cycle, e.g. `taskset -c 0 ./duty 30 &` keeps
 * 30 % of core 0 busy in 10 ms periods. It stands in for the console's software decoder using most of the CPU. */
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        return 2;
    }
    const double duty = atof(argv[1]) / 100.0, period = 0.010;
    for (;;) {
        const double start = now();
        while (now() - start < duty * period) {
        }
        usleep((useconds_t) ((1 - duty) * period * 1e6));
    }
}
