#include <curl/curl.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>

#include "http.h"
#include "http_policy.h"
#include "../i18n/i18n.h"
#include "../platform/clock.h"
#include "../platform/log.h"

namespace http {

    namespace {
        std::string g_caBundle;
        std::string g_userAgent = "PS4IPTV";

        const size_t ERROR_BODY_BYTES = 64 * 1024;   // kept of a non-2xx answer to a streaming request

        struct Transfer {
            std::string *body;
            size_t maxBytes;
            bool tooLarge = false;
            CancelFlag cancel;
            CURL *handle = nullptr;
            const std::function<bool(const char *, size_t)> *sink = nullptr;
            int route = 0;           // streaming request: 0 not decided yet, 1 the sink (2xx), 2 the body
            size_t received = 0;
            size_t streamed = 0;
            bool stopped = false;
        };

        size_t onWrite(char *data, size_t size, size_t count, void *user) {
            auto *t = (Transfer *) user;
            size_t n = size * count;
            if (t->received + n > t->maxBytes) {
                t->tooLarge = true;
                return 0;  // aborts the transfer (CURLE_WRITE_ERROR)
            }
            t->received += n;
            if (t->sink != nullptr) {
                if (t->route == 0) {
                    long status = 0;
                    curl_easy_getinfo(t->handle, CURLINFO_RESPONSE_CODE, &status);
                    t->route = status >= 200 && status < 300 ? 1 : 2;
                }
                if (t->route == 1) {
                    t->streamed += n;
                    if (!(*t->sink)(data, n)) {
                        t->stopped = true;
                        return 0;
                    }
                    return n;
                }
                if (t->body->size() < ERROR_BODY_BYTES) {
                    t->body->append(data, std::min(n, ERROR_BODY_BYTES - t->body->size()));
                }
                return n;   // an error page: its beginning is enough
            }
            t->body->append(data, n);
            return n;
        }

        int onProgress(void *user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
            auto *t = (Transfer *) user;
            return t->cancel && t->cancel->load() ? 1 : 0;  // non-zero aborts (CURLE_ABORTED_BY_CALLBACK)
        }

        // one easy handle per worker thread: keeps connections alive between requests. A plain pointer (a
        // thread_local object with a destructor needs __cxa_thread_atexit_impl, which the PS4 runtime lacks):
        // releaseThreadResources() frees it when the worker ends (JobSystem::setWorkerExitHook).
        thread_local CURL *t_handle = nullptr;

        CURL *threadHandle() {
            if (t_handle == nullptr) {
                t_handle = curl_easy_init();
            } else {
                curl_easy_reset(t_handle);
            }
            return t_handle;
        }

        bool canceled(const Request &req) {
            return req.cancel && req.cancel->load();
        }

        // scheme://host:port only: request addresses can carry credentials
        std::string originOf(const std::string &url) {
            httppolicy::Origin o;
            if (!httppolicy::parseOrigin(url, o)) {
                return "?";
            }
            return o.scheme + "://" + o.host + ":" + std::to_string(o.port);
        }

        Error mapCurl(CURLcode rc, bool tooLarge) {
            switch (rc) {
                case CURLE_ABORTED_BY_CALLBACK:
                    return Error::Canceled;
                case CURLE_WRITE_ERROR:
                    return tooLarge ? Error::TooLarge : Error::Other;
                case CURLE_OPERATION_TIMEDOUT:
                    return Error::Timeout;
                case CURLE_COULDNT_RESOLVE_HOST:
                    return Error::Dns;
                case CURLE_COULDNT_CONNECT:
                    return Error::Connect;
                case CURLE_UNSUPPORTED_PROTOCOL:
                    return Error::HttpsUnsupported;
                case CURLE_PEER_FAILED_VERIFICATION:   // 7.80: also the former CURLE_SSL_CACERT (unknown issuer)
                case CURLE_SSL_CACERT_BADFILE:
                case CURLE_SSL_ISSUER_ERROR:
                case CURLE_SSL_CRL_BADFILE:
                    return Error::TlsCertificate;
                case CURLE_SSL_CONNECT_ERROR:
                case CURLE_SSL_CERTPROBLEM:
                case CURLE_SSL_CIPHER:
                case CURLE_USE_SSL_FAILED:
                case CURLE_SSL_SHUTDOWN_FAILED:
                    return Error::Tls;
                case CURLE_RECV_ERROR:
                case CURLE_SEND_ERROR:
                case CURLE_GOT_NOTHING:
                case CURLE_PARTIAL_FILE:
                case CURLE_HTTP2:
                case CURLE_HTTP2_STREAM:
                    return Error::Interrupted;
                default:
                    return Error::Other;
            }
        }

        httppolicy::Failure failureOf(Error e) {
            switch (e) {
                case Error::None:
                    return httppolicy::Failure::None;
                case Error::Canceled:
                    return httppolicy::Failure::Canceled;
                case Error::Timeout:
                    return httppolicy::Failure::Timeout;
                case Error::Dns:
                    return httppolicy::Failure::Dns;
                case Error::Connect:
                    return httppolicy::Failure::Connect;
                case Error::Interrupted:
                    return httppolicy::Failure::Interrupted;
                case Error::Tls:
                    return httppolicy::Failure::Tls;
                case Error::TlsCertificate:
                    return httppolicy::Failure::TlsCertificate;
                case Error::TooLarge:
                    return httppolicy::Failure::TooLarge;
                case Error::Redirect:
                    return httppolicy::Failure::Redirect;
                default:
                    return httppolicy::Failure::Other;
            }
        }

        const char *refusal(httppolicy::Redirect v) {
            switch (v) {
                case httppolicy::Redirect::Downgrade:
                    return "https to http";
                case httppolicy::Redirect::OtherHost:
                    return "another host";
                case httppolicy::Redirect::BadScheme:
                    return "not http / https";
                default:
                    return "invalid address";
            }
        }

        // Content-Range: "bytes 0-1023/123456"
        size_t onHeader(char *data, size_t size, size_t count, void *user) {
            std::string line(data, size * count);
            for (char &ch: line) {
                ch = (char) (ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
            }
            size_t slash = line.rfind('/');
            if (line.compare(0, 14, "content-range:") == 0 && slash != std::string::npos) {
                long long n = strtoll(line.c_str() + slash + 1, nullptr, 10);
                *(int64_t *) user = n > 0 ? (int64_t) n : 0;
            }
            return size * count;
        }

        // one attempt: the request and the redirects the policy allows, each hop checked before it is made
        Response attempt(const Request &req, double started) {
            Response r;
            std::string url = req.url;
            bool sameHostOnly = !req.headers.empty();
            struct curl_slist *headers = nullptr;
            for (const auto &h: req.headers) {
                headers = curl_slist_append(headers, h.c_str());
            }
            for (int hop = 0;; hop++) {
                CURL *c = threadHandle();   // reset for every hop (the connection cache stays)
                if (c == nullptr) {
                    r.error = Error::Other;
                    r.detail = "curl_easy_init failed";
                    break;
                }
                Transfer t;
                r.body.clear();
                t.body = &r.body;
                t.maxBytes = req.maxBytes;
                t.cancel = req.cancel;
                t.handle = c;
                t.sink = req.sink ? &req.sink : nullptr;
                char errbuf[CURL_ERROR_SIZE] = {0};
                // redirect hops share the request's time budget
                long left = req.totalTimeoutMs - (long) ((clockx::monotonic() - started) * 1000.0);
                if (req.totalTimeoutMs > 0 && left <= 0) {
                    r.error = Error::Timeout;
                    r.detail = "time budget used up";
                    break;
                }
                curl_easy_setopt(c, CURLOPT_URL, url.c_str());
                if (req.maxBytesPerSecond > 0) {
                    curl_easy_setopt(c, CURLOPT_MAX_RECV_SPEED_LARGE, (curl_off_t) req.maxBytesPerSecond);
                }
                if (req.post) {
                    curl_easy_setopt(c, CURLOPT_POST, 1L);
                    curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long) req.body.size());
                    curl_easy_setopt(c, CURLOPT_POSTFIELDS, req.body.c_str());
                }
                if (!req.range.empty()) {
                    curl_easy_setopt(c, CURLOPT_RANGE, req.range.c_str());   // NG25 (copied by libcurl)
                }
                curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
                // only http / https, also for anything a server redirects to (http_policy.h)
                curl_easy_setopt(c, CURLOPT_PROTOCOLS, (long) (CURLPROTO_HTTP | CURLPROTO_HTTPS));
                curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS, (long) (CURLPROTO_HTTP | CURLPROTO_HTTPS));
                curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);   // each redirect is checked below
                curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, req.connectTimeoutMs);
                curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, req.totalTimeoutMs > 0 ? left : 0L);
                curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
                curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, req.stallTimeoutS);
                curl_easy_setopt(c, CURLOPT_USERAGENT, req.userAgent.empty() ? g_userAgent.c_str() : req.userAgent.c_str());
                curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");  // gzip/deflate: Xtream JSON lists shrink a lot
                curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onWrite);
                curl_easy_setopt(c, CURLOPT_WRITEDATA, &t);
                r.rangeTotal = 0;
                curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, onHeader);
                curl_easy_setopt(c, CURLOPT_HEADERDATA, &r.rangeTotal);
                curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, onProgress);
                curl_easy_setopt(c, CURLOPT_XFERINFODATA, &t);
                curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
                curl_easy_setopt(c, CURLOPT_ERRORBUFFER, errbuf);
                curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 64L * 1024);
                curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);   // libcurl's defaults, stated: never switched off
                curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
                if (!g_caBundle.empty()) {
                    curl_easy_setopt(c, CURLOPT_CAINFO, g_caBundle.c_str());
                }
                if (headers != nullptr) {
                    curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
                }
                CURLcode rc = curl_easy_perform(c);
                if (headers != nullptr) {
                    curl_easy_setopt(c, CURLOPT_HTTPHEADER, nullptr);   // the handle is reused by the next request
                }
                r.status = 0;
                curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &r.status);
                char *ct = nullptr;
                r.contentType.clear();
                if (curl_easy_getinfo(c, CURLINFO_CONTENT_TYPE, &ct) == CURLE_OK && ct) {
                    r.contentType = ct;
                }
                r.streamed += t.streamed;
                if (rc != CURLE_OK) {
                    r.error = t.stopped ? Error::Stopped : mapCurl(rc, t.tooLarge);
                    r.detail = std::string(curl_easy_strerror(rc)) + (errbuf[0] ? std::string(": ") + errbuf : "");
                    break;
                }
                char *location = nullptr;
                bool redirect = r.status >= 300 && r.status < 400 && r.status != 304
                                && curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &location) == CURLE_OK && location;
                if (!redirect) {
                    break;
                }
                std::string next = location;
                if (req.post) {
                    r.error = Error::Redirect;
                    r.detail = "a POST is not redirected: " + originOf(url) + " -> " + originOf(next);
                    break;
                }
                if (hop >= httppolicy::MAX_REDIRECTS) {
                    r.error = Error::Redirect;
                    r.detail = "more than " + std::to_string(httppolicy::MAX_REDIRECTS) + " redirects";
                    break;
                }
                httppolicy::Redirect v = httppolicy::checkRedirect(url, next, req.credentials, sameHostOnly);
                if (v != httppolicy::Redirect::Follow) {
                    r.error = Error::Redirect;
                    r.downgradeRefused = v == httppolicy::Redirect::Downgrade;
                    size_t sep = next.find("://");
                    r.detail = std::string("redirect refused (") + refusal(v) + "): " + originOf(url) + " -> "
                               + (v == httppolicy::Redirect::BadScheme && sep != std::string::npos
                                  ? next.substr(0, sep) + "://" : originOf(next));
                    break;
                }
                url = next;
            }
            curl_slist_free_all(headers);
            r.finalUrl = url;
            r.redirectedToHttps = req.url.compare(0, 8, "https://") != 0 && url.compare(0, 8, "https://") == 0;
            return r;
        }
    }

    bool globalInit(const std::string &caBundle, const std::string &userAgent) {
        g_caBundle = caBundle;
        g_userAgent = userAgent;
        CURLcode rc = curl_global_init(CURL_GLOBAL_ALL);
        curl_version_info_data *v = curl_version_info(CURLVERSION_NOW);
        LOG_I("http", "curl_global_init: %d (%s); libcurl %s, %s, features 0x%x", (int) rc, curl_easy_strerror(rc),
              v->version, v->ssl_version ? v->ssl_version : "no TLS", v->features);
        return rc == CURLE_OK;
    }

    void releaseThreadResources() {
        if (t_handle != nullptr) {
            curl_easy_cleanup(t_handle);
            t_handle = nullptr;
        }
    }

    void globalShutdown() {
        curl_global_cleanup();
    }

    const std::string &userAgent() {
        return g_userAgent;
    }

    const std::string &caBundle() {
        return g_caBundle;
    }

    Response get(const Request &req) {
        double started = clockx::monotonic();
        Response r;
        if (!httppolicy::schemeAllowed(req.url)) {
            r.error = Error::HttpsUnsupported;
            r.detail = "only http:// and https:// addresses are requested";
            r.attempts = 0;
            return r;
        }
        int maxRetries = req.retries < 0 ? 0 : req.retries > httppolicy::MAX_RETRIES ? httppolicy::MAX_RETRIES : req.retries;
        for (int retry = 0;; retry++) {
            r = attempt(req, started);
            r.attempts = retry + 1;
            double elapsed = clockx::monotonic() - started;
            r.seconds = elapsed;
            if (r.streamed > 0) {
                break;   // the sink has part of the data: another attempt would repeat it
            }
            if (!httppolicy::shouldRetry(failureOf(r.error), r.status, elapsed, req.totalTimeoutMs, retry, maxRetries,
                                         canceled(req))) {
                break;
            }
            double pause = httppolicy::backoffSeconds(retry + 1);
            std::string why = r.error == Error::None ? "HTTP " + std::to_string(r.status) : r.detail;
            LOG_I("http", "%s: %s - retry %d of %d in %.2fs", originOf(req.url).c_str(), why.c_str(), retry + 1,
                  maxRetries, pause);
            // the pause in small steps: a cancel (screen closed, source switched) ends it at once. A timed condition
            // wait like the download worker's (hardware-proven), not this_thread::sleep_for (musl's nanosleep path),
            // and the deadline from clockx::monotonic (steady_clock is process CPU time on the PS4)
            double until = clockx::monotonic() + pause;
            std::mutex m;
            std::condition_variable cv;
            std::unique_lock<std::mutex> lock(m);
            while (clockx::monotonic() < until && !canceled(req)) {
                cv.wait_for(lock, std::chrono::milliseconds(25));
            }
            if (canceled(req)) {
                int done = retry + 1;
                r = Response();
                r.error = Error::Canceled;
                r.detail = "canceled";
                r.attempts = done;
                r.seconds = clockx::monotonic() - started;
                break;
            }
        }
        return r;
    }

    std::string describe(const Response &r) {
        switch (r.error) {
            case Error::None:
                return r.status >= 200 && r.status < 300 ? i18n::tr("net.ok")
                                                         : i18n::tr("net.http_error", {std::to_string(r.status)});
            case Error::Canceled:
                return i18n::tr("net.canceled");
            case Error::Timeout:
                return i18n::tr("net.timeout");
            case Error::Dns:
                return i18n::tr("net.dns");
            case Error::Connect:
                return i18n::tr("net.connect");
            case Error::Tls:
                return i18n::tr("net.tls");
            case Error::TlsCertificate:
                return i18n::tr("net.tls_certificate");
            case Error::Interrupted:
                return i18n::tr("net.interrupted");
            case Error::Redirect:
                return i18n::tr(r.downgradeRefused ? "net.https_downgrade" : "net.unsafe_redirect");
            case Error::TooLarge:
                return i18n::tr("net.too_large");
            case Error::HttpsUnsupported:
                return i18n::tr("net.unsupported_protocol");
            default:
                return i18n::tr("net.failed");
        }
    }
}
