// NG25: see subtitle_check_service.h.

#include "subtitle_check_service.h"

#include <cstdio>
#include <memory>

#include "../i18n/i18n.h"
#include "../network/http.h"
#include "../network/netguard.h"
#include "../platform/clock.h"
#include "../platform/fs.h"
#include "../platform/log.h"
#include "../player/tracks.h"

namespace {

    const char *errorName(http::Error e) {
        switch (e) {
            case http::Error::Canceled: return "stopped";
            case http::Error::Timeout: return "timed out";
            case http::Error::Dns: return "name not found";
            case http::Error::Connect: return "no connection";
            case http::Error::Tls:
            case http::Error::TlsCertificate: return "TLS failed";
            case http::Error::Interrupted: return "connection interrupted";
            case http::Error::Redirect: return "redirect refused";
            case http::Error::TooLarge: return "no byte ranges (the whole file was sent)";
            default: return "request failed";
        }
    }

    // the file over HTTP, a byte range per read, with mpv's identity
    class HttpSource : public mkvscan::Source {
    public:
        HttpSource(const SubtitleCheckService::Request &r, netguard::Flag cancel) : req(r), cancel(std::move(cancel)) {}

        bool read(int64_t pos, size_t len, std::string &out, std::string &error) override {
            http::Response r = get(resolved.empty() ? req.address : resolved, pos, len);
            if (!resolved.empty() && !r.ok() && r.error != http::Error::Canceled && !cancel->load()) {
                resolved.clear();   // a streaming server's address can expire: once more from the address mpv opened
                r = get(req.address, pos, len);
            }
            if (r.error != http::Error::None) {
                error = cancel->load() ? "stopped" : errorName(r.error);
                return false;
            }
            if (r.status == 200 && pos == 0 && r.body.size() < len) {
                total = (int64_t) r.body.size();   // a small file sent whole
            } else if (r.status != 206) {
                char buf[48];
                std::snprintf(buf, sizeof(buf), r.status == 200 ? "no byte ranges" : "HTTP %ld", r.status);
                error = buf;
                return false;
            }
            if (r.rangeTotal > 0) {
                total = r.rangeTotal;
            }
            if (!r.finalUrl.empty()) {
                resolved = r.finalUrl;
            }
            out = std::move(r.body);
            if (out.size() > len) {
                out.resize(len);
            }
            return true;
        }

        int64_t size() override { return total; }

    private:
        http::Response get(const std::string &url, int64_t pos, size_t len) {
            http::Request q;
            q.url = url;
            q.userAgent = req.userAgent;
            q.headers = req.headers;
            q.range = std::to_string(pos) + "-" + std::to_string(pos + (int64_t) len - 1);
            q.maxBytes = len + 64 * 1024;
            q.connectTimeoutMs = 10000;
            q.totalTimeoutMs = 60000;
            q.stallTimeoutS = 15;
            q.retries = 1;
            q.cancel = cancel;
            return http::get(q);
        }

        const SubtitleCheckService::Request &req;
        netguard::Flag cancel;
        std::string resolved;   // the address the last answer came from (after redirects)
        int64_t total = -1;
    };

    class FileSource : public mkvscan::Source {
    public:
        explicit FileSource(const std::string &path) : f(std::fopen(path.c_str(), "rb")) {
            if (f && std::fseek(f, 0, SEEK_END) == 0) {
                total = (int64_t) std::ftell(f);
            }
        }

        ~FileSource() override {
            if (f) {
                std::fclose(f);
            }
        }

        bool read(int64_t pos, size_t len, std::string &out, std::string &error) override {
            if (!f || std::fseek(f, (long) pos, SEEK_SET) != 0) {
                error = "cannot read the file";
                return false;
            }
            out.resize(len);
            out.resize(std::fread(&out[0], 1, len, f));
            return true;
        }

        int64_t size() override { return total; }

    private:
        FILE *f;
        int64_t total = -1;
    };

    std::string languages(const std::vector<const subcheck::TrackRecord *> &list) {
        std::string out;
        for (const auto *t: list) {
            std::string name = tracks::languageName(t->lang);
            if (name.empty()) {
                name = t->name.empty() ? "#" + std::to_string(t->number) : t->name;
            }
            if (out.find(name) == std::string::npos) {
                out += (out.empty() ? "" : ", ") + name;
            }
        }
        return out;
    }
}

SubtitleCheckService::SubtitleCheckService(JobSystem &jobs, std::string dataDir,
                                           std::function<void(const std::string &)> toast)
        : jobs(jobs), folder(fs::join(dataDir, subcheck::DIR)), toast(std::move(toast)) {}

SubtitleCheckService::~SubtitleCheckService() {
    token.cancel();
}

void SubtitleCheckService::request(Request r) {
    if (r.address.empty() || r.key.empty()) {
        return;
    }
    if ((running && current.key == r.key)) {
        return;
    }
    for (const auto &q: queue) {
        if (q.key == r.key) {
            return;
        }
    }
    if (!subcheck::due(folder, r.key, clockx::unixNow())) {
        return;   // checked before: the verdict is kept
    }
    if (queue.size() >= MAX_QUEUED) {
        queue.pop_front();
    }
    LOG_I("subtitles", "subtitle check (NG25) queued: an embedded text track was on without a line on screen");
    queue.push_back(std::move(r));
}

void SubtitleCheckService::update(bool streamOpen, bool downloading, double now) {
    if (streamOpen || downloading) {
        quietSince = -1;
        if (running) {
            token.cancel();   // its completion puts it back in the queue
        }
        return;
    }
    if (quietSince < 0) {
        quietSince = now;
    }
    if (!running && !queue.empty() && now - quietSince >= QUIET_SECONDS) {
        start();
    }
}

void SubtitleCheckService::start() {
    current = std::move(queue.front());
    queue.pop_front();
    running = true;
    token = CancelToken();
    struct Outcome {
        subcheck::Record record;
        bool stopped = false;
        double seconds = 0;
    };
    auto out = std::make_shared<Outcome>();
    const Request req = current;
    const std::string dir = folder;
    const unsigned since = netguard::generation();
    CancelToken t = token;
    jobs.submit(JobPriority::Low, "subtitle check", [out, req, dir, since, t](const CancelToken &job) {   // i18n-exempt: job name
        const netguard::Flag flag = t.shared();
        netguard::Hold hold(flag, since);
        std::string err;
        if (!fs::ensureDir(dir, &err)) {
            out->record.error = "folder: " + err;
            return;
        }
        const double started = clockx::monotonic();
        auto canceled = [&] { return flag->load() || job.canceled(); };
        mkvscan::Limits limits;   // defaults: about 30 - 50 MB read at most, 48 requests
        if (req.local) {
            FileSource src(req.address);
            out->record = subcheck::check(src, limits, canceled, dir, req.key, clockx::unixNow(), out->stopped);
        } else {
            HttpSource src(req, flag);
            out->record = subcheck::check(src, limits, canceled, dir, req.key, clockx::unixNow(), out->stopped);
        }
        out->seconds = clockx::monotonic() - started;
        if (!out->stopped) {
            subcheck::trim(dir, subcheck::MAX_RECORDS);
        }
    }, [this, out, req]() {
        running = false;
        if (out->stopped) {
            LOG_I("subtitles", "subtitle check (NG25) stopped: a stream opened (queued again)");
            if (queue.size() < MAX_QUEUED) {
                queue.push_front(req);
            }
            return;
        }
        const subcheck::Record &r = out->record;
        LOG_I("subtitles", "subtitle check (NG25) in %.1f s: %s%s%s", out->seconds, r.summary.c_str(),
              r.error.empty() ? "" : "; failed: ", r.error.c_str());
        std::vector<const subcheck::TrackRecord *> rescued, faulty;
        for (const auto &w: req.watched) {
            const subcheck::TrackRecord *t = subcheck::find(r, w.srcId);
            if (t == nullptr || w.textSeconds > 0) {
                continue;
            }
            if (!t->file.empty()) {
                rescued.push_back(t);
            } else if (subcheck::broken(t->where)) {
                faulty.push_back(t);
            }
        }
        if (!rescued.empty()) {
            toast(i18n::tr("subcheck.rescued", {languages(rescued)}));
        } else if (!faulty.empty()) {
            toast(i18n::tr("subcheck.faulty", {languages(faulty)}));
        }
    });
}
