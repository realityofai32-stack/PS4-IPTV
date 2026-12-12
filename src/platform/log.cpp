#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

#include "log.h"
#include "clock.h"
#include "fs.h"
#include "redact.h"

#ifdef __PS4__
#include <orbis/libkernel.h>
#endif

namespace {

    // Verbose mpv output is capped so a long session cannot fill the disk; errors and warnings
    // are always written.
    const long MAX_LOG_BYTES = 16L * 1024 * 1024;
    // errors and warnings are written past MAX_LOG_BYTES, but not without end: a flood of them (a damaged stream,
    // a font search per glyph) must not fill /data and cost a write per line for the rest of the session
    const long HARD_MAX_LOG_BYTES = 24L * 1024 * 1024;
    const size_t MAX_RECENT_LINES = 400;
    const size_t MAX_LINE_LENGTH = 1500;

    // NG13-FIX3: a line costs its caller only the formatting. The file write, its flush and the kernel debug output
    // are done by one writer thread, in order. The NG13-FIX2 console report: on the main thread, one log line took
    // 16-17 ms (HW1_PLAYBACK, every 5 s) and up to 138 ms (HW3_PROGRESS), each a missed refresh and later an mpv
    // drop during 59.94 fps playback. Errors still wait until they are in the file; flush() waits for every line.
    const size_t MAX_QUEUED_LINES = 4096;   // a writer this far behind makes the callers wait (never drops a line)

    std::mutex g_mutex;                     // recent lines, the queue, the status
    std::mutex g_ioMutex;                   // the file: g_file, g_bytes, the cap notices
    std::condition_variable g_wake, g_drained;
    std::deque<std::pair<diag::Level, std::string>> g_queue;
    uint64_t g_queued = 0, g_written = 0;
    diag::WriterStats g_stats;              // under g_mutex
    std::thread g_writer;
    bool g_writerRunning = false, g_stopWriter = false;
    FILE *g_file = nullptr;
#ifdef PS4IPTV_LOG_TEST_HOOKS
    int g_testWriteDelayMs = 0;
#endif
    long g_bytes = 0;
    bool g_capNoticeWritten = false;
    bool g_hardCapNoticeWritten = false;
    diag::FileStatus g_status;
    std::deque<std::string> g_recent;
    double g_startTime = 0;
    bool g_verbose = false;

    double now() {
        using namespace std::chrono;
        return (double) duration_cast<microseconds>(system_clock::now().time_since_epoch()).count() / 1000000.0;
    }

    const char *levelTag(diag::Level level) {
        switch (level) {
            case diag::Level::Error:
                return "E";
            case diag::Level::Warn:
                return "W";
            case diag::Level::Info:
                return "I";
            default:
                return "V";
        }
    }

    std::string errnoText(const char *operation, const std::string &path) {
        int e = errno;
        return diag::format("%s(%s) failed: errno %d (%s)", operation, path.c_str(), e, strerror(e));
    }

    // one line into the file (g_ioMutex held): the size caps as before
    void store(diag::Level level, const std::string &line) {
        if (g_file == nullptr) {
            return;
        }
        bool capped = g_bytes > MAX_LOG_BYTES;
        if (capped && !g_capNoticeWritten) {
            fputs("# log size cap reached: verbose/info lines are no longer written\n", g_file);
            g_capNoticeWritten = true;
        }
        bool hardCapped = g_bytes > HARD_MAX_LOG_BYTES;
        if (hardCapped && !g_hardCapNoticeWritten) {
            fputs("# hard log size cap reached: nothing more is written in this session\n", g_file);
            g_hardCapNoticeWritten = true;
        }
        if (!hardCapped && (!capped || level <= diag::Level::Warn)) {
            fputs(line.c_str(), g_file);
            fputc('\n', g_file);
            g_bytes += (long) line.size() + 1;
        }
    }

    void debugOut(diag::Level level, const std::string &line) {
#ifdef __PS4__
        // mirror to the kernel debug output (same call libcross2d's PS4Sys::print uses)
        if (level != diag::Level::Verbose) {
            std::string kline = "[PS4IPTV] " + line + "\n";
            sceKernelDebugOutText(0, kline.c_str());
        }
#else
        (void) level;
        (void) line;
#endif
    }

    // Takes what is queued, writes it, flushes once, then the next lines. Each line is in the file soon after it was
    // logged: the thread wakes for it, and a slow write only makes the next batch larger.
    void writerLoop() {
        std::deque<std::pair<diag::Level, std::string>> batch;
        bool last = false;
        while (!last) {
            std::unique_lock<std::mutex> io(g_ioMutex, std::defer_lock);
            {
                std::unique_lock<std::mutex> lock(g_mutex);
                g_wake.wait(lock, [] { return g_stopWriter || !g_queue.empty(); });
                batch.swap(g_queue);
                if (g_stopWriter) {
                    // the last batch: what is queued now. Callers write their own lines from here on, after it
                    // (they wait for the file, which this thread takes before they can)
                    last = true;
                    g_writerRunning = false;
                    io.lock();
                }
                g_drained.notify_all();   // room in the queue again
            }
            if (!io.owns_lock()) {
                io.lock();
            }
            const double t0 = clockx::monotonic();
            for (const auto &l: batch) {
                store(l.first, l.second);
            }
            if (g_file != nullptr && !batch.empty()) {
                fflush(g_file);
            }
#ifdef PS4IPTV_LOG_TEST_HOOKS
            if (g_testWriteDelayMs > 0 && !batch.empty()) {   // a slow drive, in the host test
                std::this_thread::sleep_for(std::chrono::milliseconds(g_testWriteDelayMs));
            }
#endif
            io.unlock();
            const double t1 = clockx::monotonic();
            for (const auto &l: batch) {
                debugOut(l.first, l.second);
            }
            const double t2 = clockx::monotonic();
            const size_t n = batch.size();
            batch.clear();
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_written += n;
                if (n > 0) {
                    g_stats.lines += n;
                    g_stats.writes++;
                    g_stats.writeMs += (t1 - t0) * 1000;
                    g_stats.worstWriteMs = std::max(g_stats.worstWriteMs, (t1 - t0) * 1000);
                    g_stats.worstDebugMs = std::max(g_stats.worstDebugMs, (t2 - t1) * 1000);
                }
            }
            g_drained.notify_all();
        }
    }

    // every queued line written, the thread ended (lines from now on are written by their callers)
    void stopWriter() {
        std::thread t;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (!g_writerRunning || !g_writer.joinable()) {
                return;   // not running, or another caller is stopping it
            }
            g_stopWriter = true;
            t = std::move(g_writer);
        }
        g_wake.notify_all();
        t.join();
    }

}

namespace diag {

    std::string format(const char *fmt, ...) {
        char buf[2048];
        va_list args;
        va_start(args, fmt);
        vsnprintf(buf, sizeof(buf), fmt, args);
        va_end(args);
        return buf;
    }

    void init(const std::string &dir) {
        stopWriter();   // a second init (tests): the earlier file's lines first
        std::lock_guard<std::mutex> state(g_mutex);
        std::lock_guard<std::mutex> lock(g_ioMutex);
        g_startTime = now();

        std::string base = dir;  // log directory
        while (!base.empty() && base.back() == '/') {
            base.pop_back();
        }
        g_status.path = base + "/log.txt";

        std::string error;
        if (!fs::ensureDir(base, &error)) {
            g_status.ok = false;
            g_status.detail = error;
            return;
        }

        // keep the previous session
        std::string prev = base + "/log.prev.txt";
        remove(prev.c_str());
        rename(g_status.path.c_str(), prev.c_str());

        g_file = fopen(g_status.path.c_str(), "w");
        if (g_file == nullptr) {
            g_status.ok = false;
            g_status.detail = errnoText("fopen", g_status.path);
            return;
        }

        // prove the file is really writable before relying on it
        const char *probe = "# V7 Player log\n";
        size_t len = strlen(probe);
        if (fwrite(probe, 1, len, g_file) != len || fflush(g_file) != 0) {
            g_status.ok = false;
            g_status.detail = errnoText("fwrite", g_status.path);
            fclose(g_file);
            g_file = nullptr;
            return;
        }
        g_bytes = (long) len;
        g_capNoticeWritten = false;
        g_hardCapNoticeWritten = false;
        g_status.ok = true;
        g_status.detail = "writable";
        static const bool stopAtExit = std::atexit([] { stopWriter(); }) == 0;   // before the statics it uses go
        (void) stopAtExit;
        g_stopWriter = false;
        g_writer = std::thread(writerLoop);
        g_writerRunning = true;
    }

    void shutdown() {
        stopWriter();
        std::lock_guard<std::mutex> lock(g_ioMutex);
        if (g_file != nullptr) {
            fflush(g_file);
            fclose(g_file);
            g_file = nullptr;
        }
    }

    FileStatus fileStatus() {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_status;
    }

    double uptime() {
        return now() - g_startTime;
    }

    void setVerbose(bool enabled) {
        g_verbose = enabled;
    }

    bool verbose() {
        return g_verbose;
    }

    static void writeLine(Level level, const std::string &component, const std::string &message, bool waitForError) {
        if (level == Level::Verbose && !g_verbose) {
            return;
        }
        std::string msg = redact::apply(message);
        while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r')) {
            msg.pop_back();
        }
        if (msg.size() > MAX_LINE_LENGTH) {
            msg = msg.substr(0, MAX_LINE_LENGTH) + "...(truncated)";
        }

        std::string line = format("[%9.3f] %s %-10s ", uptime(), levelTag(level), component.c_str()) + msg;

        std::unique_lock<std::mutex> lock(g_mutex);
        if (level != Level::Verbose) {
            g_recent.push_back(line);
            while (g_recent.size() > MAX_RECENT_LINES) {
                g_recent.pop_front();
            }
        }
        if (!g_writerRunning) {
            // before init, after shutdown: written here, as before
            std::lock_guard<std::mutex> io(g_ioMutex);
            store(level, line);
            if (g_file != nullptr) {
                fflush(g_file);
            }
            debugOut(level, line);
            return;
        }
        g_drained.wait(lock, [] { return g_queue.size() < MAX_QUEUED_LINES || !g_writerRunning; });
        g_queue.emplace_back(level, std::move(line));
        g_stats.mostQueued = std::max(g_stats.mostQueued, (uint64_t) g_queue.size());
        const uint64_t mine = ++g_queued;
        g_wake.notify_one();
        if (level == Level::Error && waitForError) {
            // an error is in the file before the caller goes on (it may be the last thing the app does)
            g_drained.wait(lock, [mine] { return g_written >= mine; });   // every queued line is written
        }
    }

    void write(Level level, const std::string &component, const std::string &message) {
        writeLine(level, component, message, true);
    }

    void writeQueued(Level level, const std::string &component, const std::string &message) {
        writeLine(level, component, message, false);
    }

#ifdef PS4IPTV_LOG_TEST_HOOKS
    void testWriteDelay(int ms) {
        std::lock_guard<std::mutex> io(g_ioMutex);
        g_testWriteDelayMs = ms;
    }

    bool testWriterRunning() {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_writerRunning;
    }
#endif

    WriterStats writerStats(bool restart) {
        std::lock_guard<std::mutex> lock(g_mutex);
        WriterStats s = g_stats;
        s.running = g_writerRunning;
        if (restart) {
            g_stats = WriterStats();
        }
        return s;
    }

    void flush() {
        std::unique_lock<std::mutex> lock(g_mutex);
        const uint64_t target = g_queued;
        g_drained.wait(lock, [target] { return g_written >= target; });
    }

    void writef(Level level, const char *component, const char *fmt, ...) {
        char buf[2048];
        va_list args;
        va_start(args, fmt);
        vsnprintf(buf, sizeof(buf), fmt, args);
        va_end(args);
        write(level, component, buf);
    }

    bool copyLogTo(const std::string &dest, std::string &error) {
        flush();
        std::lock_guard<std::mutex> lock(g_ioMutex);
        if (g_file == nullptr) {
            error = "no log file open (" + g_status.detail + ")";
            return false;
        }
        fflush(g_file);
        FILE *in = fopen(g_status.path.c_str(), "rb");
        if (in == nullptr) {
            error = errnoText("fopen", g_status.path);
            return false;
        }
        FILE *out = fopen(dest.c_str(), "wb");
        if (out == nullptr) {
            error = errnoText("fopen", dest);
            fclose(in);
            return false;
        }
        static char buf[64 * 1024];
        size_t n;
        bool ok = true;
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
            if (fwrite(buf, 1, n, out) != n) {
                error = errnoText("fwrite", dest);
                ok = false;
                break;
            }
        }
        fclose(in);
        if (fclose(out) != 0 && ok) {
            error = errnoText("fclose", dest);
            ok = false;
        }
        return ok;
    }

    std::vector<std::string> recent(size_t maxLines) {
        std::lock_guard<std::mutex> lock(g_mutex);
        size_t n = std::min(maxLines, g_recent.size());
        return {g_recent.end() - (long) n, g_recent.end()};
    }
}
