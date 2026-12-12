// Persistent application log (from the hardware-validated playback test logger).
//
// - one file per session (<dir>/log.txt), the previous session is kept as <dir>/log.prev.txt
// - every line is redacted (redact::apply) before it is stored anywhere
// - thread safe: mpv/SDL callbacks may log from their own threads
// - each line is flushed so the file survives a crash (by the log's writer thread since NG13-FIX3; see flush())
// - the most recent lines are kept in memory for the on-screen diagnostics page

#ifndef PS4IPTV_PLATFORM_LOG_H
#define PS4IPTV_PLATFORM_LOG_H

#include <cstdint>
#include <string>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#define PS4IPTV_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define PS4IPTV_PRINTF(fmt, args)
#endif

namespace diag {

    enum class Level {
        Error = 0,
        Warn = 1,
        Info = 2,
        Verbose = 3
    };

    struct FileStatus {
        bool ok = false;
        std::string path;
        std::string detail;  // "writable" or the failing operation + errno text
    };

    void init(const std::string &dir);

    // Verbose lines are dropped unless enabled (Debug builds enable them at startup).
    void setVerbose(bool enabled);

    bool verbose();

    void shutdown();

    FileStatus fileStatus();

    double uptime();

    void write(Level level, const std::string &component, const std::string &message);

    // NG20-FIX1: as write(), but an error is only queued, as other lines are: for errors reported by others (mpv,
    // FFmpeg) that do not end the app. NG20's console log: mpv's ~100-line shader dumps as errors held the drawing
    // thread ~7 ms a line (up to 0.4 s), until each was in the file.
    void writeQueued(Level level, const std::string &component, const std::string &message);

    void writef(Level level, const char *component, const char *fmt, ...) PS4IPTV_PRINTF(3, 4);

    // NG13-FIX3: lines are written by the log's own thread, in order, soon after they are logged (errors before
    // write returns). Waits until every line logged before it is in the file: before a deliberate end of the app.
    void flush();

    // what the writer thread did since the last restart: its writes, each with the file's flush, and the kernel debug
    // output after them; the most lines that waited for it
    struct WriterStats {
        bool running = false;
        uint64_t lines = 0, writes = 0, mostQueued = 0;
        double writeMs = 0, worstWriteMs = 0, worstDebugMs = 0;
    };
    WriterStats writerStats(bool restart = false);

#ifdef PS4IPTV_LOG_TEST_HOOKS
    void testWriteDelay(int ms);   // host test only: each write of the writer thread also waits this long
    bool testWriterRunning();
#endif

    std::vector<std::string> recent(size_t maxLines);

    // Copies the current log file to dest (e.g. a USB stick). Returns false with a reason on failure.
    bool copyLogTo(const std::string &dest, std::string &error);

    std::string format(const char *fmt, ...) PS4IPTV_PRINTF(1, 2);
}

#define LOG_E(component, ...) diag::writef(diag::Level::Error, component, __VA_ARGS__)
#define LOG_W(component, ...) diag::writef(diag::Level::Warn, component, __VA_ARGS__)
#define LOG_I(component, ...) diag::writef(diag::Level::Info, component, __VA_ARGS__)
#if defined(PS4IPTV_ENGINEERING) || !defined(__PS4__)
#define LOG_V(component, ...) diag::writef(diag::Level::Verbose, component, __VA_ARGS__)
#else
// NG15: a consumer release has no verbose lines at all (PS4IPTV_ENGINEERING=OFF), not even their formatting. NG25: the
// call stays in the source behind a constant false (never run, removed by the compiler), so its arguments are still
// type-checked and the values made only for it do not become unused variables
#define LOG_V(component, ...) do { if (false) { diag::writef(diag::Level::Verbose, component, __VA_ARGS__); } } while (0)
#endif

#endif // PS4IPTV_PLATFORM_LOG_H
