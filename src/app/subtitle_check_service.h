// NG25: the subtitle check after a film stopped (player/subtitle_check.h), in the app.
//
// The player screen hands over what it played when the film stops or the next one starts (request()). Checks wait in a
// short queue and run on a job worker only while no stream is open and no download is transferring: the file is read
// with the address, User-Agent and request headers mpv used (byte ranges over HTTP, or the local file). A stream
// opening stops the check at once (network/netguard.h) and puts it back in the queue. The verdict goes to the log (one
// line, no address) and, when the viewer's track was faulty, to a message.

#ifndef PS4IPTV_APP_SUBTITLE_CHECK_SERVICE_H
#define PS4IPTV_APP_SUBTITLE_CHECK_SERVICE_H

#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "../network/jobs.h"
#include "../player/subtitle_check.h"

class SubtitleCheckService {
public:
    static constexpr size_t MAX_QUEUED = 3;
    static constexpr double QUIET_SECONDS = 3;   // nothing open for this long before a check starts

    struct Request {
        std::string key;              // subcheck::key of the item
        std::string address;          // as mpv opened it (may carry credentials: never logged or stored)
        bool local = false;
        std::string userAgent;
        std::vector<std::string> headers;
        std::vector<subcheck::Watch> watched;
    };

    // toast: a message for the viewer (main thread)
    SubtitleCheckService(JobSystem &jobs, std::string dataDir, std::function<void(const std::string &)> toast);

    ~SubtitleCheckService();

    // the folder records and rescued files are kept in
    const std::string &dir() const { return folder; }

    // main thread: a film stopped; queued when it is worth checking and no check of it is due already
    void request(Request r);

    // main thread, every frame: streamOpen / downloading stop a running check (it is queued again) and hold the queue
    void update(bool streamOpen, bool downloading, double now);

private:
    void start();

    JobSystem &jobs;
    std::string folder;
    std::function<void(const std::string &)> toast;
    std::deque<Request> queue;
    bool running = false;
    Request current;
    CancelToken token;
    double quietSince = -1;
};

#endif // PS4IPTV_APP_SUBTITLE_CHECK_SERVICE_H
