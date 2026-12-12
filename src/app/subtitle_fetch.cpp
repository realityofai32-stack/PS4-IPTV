#include "subtitle_fetch.h"
#include "../network/http.h"
#include "../player/subtitle_text.h"

namespace subfetch {

    extsubs::Fetch http() {
        return [](const std::string &url, const std::string &userAgent, std::string &body, std::string &error,
                  const CancelToken &cancel) {
            http::Request req;
            req.url = url;
            req.userAgent = userAgent;
            req.cancel = cancel.shared();
            // the files of one source load one after the other (player/external_subtitles.h): a stalled or slow server
            // must not hold the next file back for long, and a file that fails is simply not offered (no retry)
            req.connectTimeoutMs = 8000;
            req.totalTimeoutMs = 15000;
            req.stallTimeoutS = 8;
            req.maxBytes = subtext::MAX_BYTES;
            req.retries = 0;
            http::Response r = http::get(req);
            if (r.ok()) {
                body = std::move(r.body);
                return true;
            }
            switch (r.error) {
                case http::Error::None:
                    error = "HTTP " + std::to_string(r.status);
                    break;
                case http::Error::Canceled:
                    error = "canceled";
                    break;
                case http::Error::Timeout:
                    error = "timeout";
                    break;
                case http::Error::Dns:
                    error = "name not resolved";
                    break;
                case http::Error::Connect:
                    error = "connection failed";
                    break;
                case http::Error::Tls:
                    error = "secure connection failed";
                    break;
                case http::Error::TlsCertificate:
                    error = "certificate not trusted";
                    break;
                case http::Error::TooLarge:
                    error = "too large";
                    break;
                case http::Error::Redirect:
                    error = "redirect refused";
                    break;
                default:
                    error = "download failed";
                    break;
            }
            return false;
        };
    }
}
