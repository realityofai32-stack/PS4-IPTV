// Stand-ins for the app's log and exit trace (the engine calls them; this tool only renders pictures).
#include <cstdarg>
#include <cstdio>
#include "platform/log.h"
#include "platform/termination.h"
namespace diag {
    void writef(Level, const char *component, const char *fmt, ...) {
        if (getenv("V7_RENDER_LOG") == nullptr) return;
        va_list a;
        va_start(a, fmt);
        fprintf(stderr, "[%s] ", component);
        vfprintf(stderr, fmt, a);
        fputc('\n', stderr);
        va_end(a);
    }
}
namespace exitflow { void step(Step) {} }
