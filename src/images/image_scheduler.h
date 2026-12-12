// Which images to load next (host-testable, single-threaded: used from the main thread only).
//
// The screen calls want() with the URLs it needs in priority order (selected item, visible rows, a small
// prefetch window) every time the selection moves. want() replaces the queue, so images that scrolled
// away before their turn are never fetched. At most maxInFlight loads run at once; a URL is never queued
// or loaded twice. Failures are remembered: permanent ones (404, not an image) for the session,
// network errors (NG28) first briefly - quickRetries[0], [1], ... seconds - then retryAfter seconds each time.
// NG28: retryFailed() (a catalog's Refresh) lets every failed image be tried once more; unwanted() names loads
// in flight the screen no longer asks for, and cancel() frees their place.

#ifndef PS4IPTV_IMAGES_IMAGE_SCHEDULER_H
#define PS4IPTV_IMAGES_IMAGE_SCHEDULER_H

#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace images {

    class Scheduler {

    public:

        struct Config {
            int maxInFlight = 3;       // NG28: 3 (was 2); the app has 6 workers (app.cpp)
            size_t maxQueue = 48;      // NG28: 48 (was 40): the cells on screen and two rows of prefetch
            double retryAfter = 120;   // seconds, after a network error once the quick retries are used
            std::vector<double> quickRetries = {2, 10, 60};   // NG28: seconds after the 1st, 2nd, 3rd network error
        };

        enum class State {
            Unknown,
            Queued,
            Loading,
            Ready,
            Failed
        };

        enum class Result {
            Ok,
            RetryLater,   // network error / timeout
            Permanent     // HTTP 4xx, not an image, decode failure
        };

        Scheduler();

        explicit Scheduler(Config config) : cfg(config) {}

        void want(const std::vector<std::string> &urls, double now);

        // the next URL to load (now Loading), or "" at the in-flight limit / when nothing is queued
        std::string next();

        void finished(const std::string &url, Result result, double now);

        State state(const std::string &url) const;

        // a Ready image left the memory cache: it may be requested again
        void forget(const std::string &url);

        // forget everything except loads in flight (cache cleared)
        void reset();

        // NG28: every failed image may be tried again (the next want() queues it); its retry count starts over.
        // Returns how many there were.
        int retryFailed();

        // NG28: loads in flight that are not in `urls` (what the screen wants now)
        std::vector<std::string> unwanted(const std::vector<std::string> &urls) const;

        // NG28: a load in flight was cancelled: its place is free and it may be wanted again (no failure kept)
        void cancel(const std::string &url);

        // NG28: network failures of this image so far (0 once it loaded)
        int failures(const std::string &url) const;

        int inFlight() const { return loading; }

        size_t queued() const { return queue.size(); }

    private:

        struct Item {
            State state = State::Unknown;
            double retryAt = 0;   // Failed: may be queued again after this time (< 0: never)
            int failures = 0;     // NG28: network failures in a row
        };

        Config cfg;
        std::unordered_map<std::string, Item> items;
        std::deque<std::string> queue;
        int loading = 0;
    };
}

#endif // PS4IPTV_IMAGES_IMAGE_SCHEDULER_H
