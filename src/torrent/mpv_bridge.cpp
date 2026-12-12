#include "mpv_bridge.h"

#include <algorithm>
#include <atomic>
#include <mutex>

#include <mpv/client.h>
#include <mpv/stream_cb.h>

#include "engine.h"
#include "../platform/log.h"

namespace torrent {
    namespace bridge {

        namespace {
            std::mutex g_mutex;
            std::function<std::shared_ptr<Stream>(int)> g_resolver;

            struct Cookie {
                std::shared_ptr<Stream> stream;
                int64_t pos = 0;
                std::atomic<bool> cancel{false};
            };

            int64_t readFn(void *cookie, char *buf, uint64_t nbytes) {
                auto *c = static_cast<Cookie *>(cookie);
                int64_t n = c->stream->read(c->pos, buf, (int64_t) std::min<uint64_t>(nbytes, 1u << 20), &c->cancel);
                if (n > 0) {
                    c->pos += n;
                    return n;
                }
                return n == 0 ? 0 : -1;   // 0: the end; -1: closed, cancelled or failed (mpv stops reading)
            }

            int64_t seekFn(void *cookie, int64_t offset) {
                auto *c = static_cast<Cookie *>(cookie);
                int64_t size = c->stream->size();
                if (offset < 0 || (size >= 0 && offset > size)) {
                    return MPV_ERROR_GENERIC;
                }
                c->pos = offset;
                c->stream->prefetch(offset);   // its pieces are asked for before mpv reads there
                return offset;
            }

            int64_t sizeFn(void *cookie) {
                int64_t size = static_cast<Cookie *>(cookie)->stream->size();
                return size >= 0 ? size : (int64_t) MPV_ERROR_UNSUPPORTED;
            }

            void closeFn(void *cookie) {
                delete static_cast<Cookie *>(cookie);   // the stream itself is closed by the player screen
            }

            void cancelFn(void *cookie) {
                static_cast<Cookie *>(cookie)->cancel = true;
            }

            int openFn(void *, char *uri, mpv_stream_cb_info *info) {
                int id = idOf(uri != nullptr ? uri : "");
                std::shared_ptr<Stream> s;
                {
                    std::lock_guard<std::mutex> l(g_mutex);
                    if (id >= 0 && g_resolver) {
                        s = g_resolver(id);
                    }
                }
                if (!s || s->size() < 0) {
                    LOG_W("torrent", "player: stream %d is not open", id);
                    return MPV_ERROR_LOADING_FAILED;
                }
                auto *c = new Cookie();
                c->stream = std::move(s);
                info->cookie = c;
                info->read_fn = readFn;
                info->seek_fn = seekFn;
                info->size_fn = sizeFn;
                info->close_fn = closeFn;
                info->cancel_fn = cancelFn;
                return 0;
            }
        }

        void setResolver(std::function<std::shared_ptr<Stream>(int)> resolver) {
            std::lock_guard<std::mutex> l(g_mutex);
            g_resolver = std::move(resolver);
        }

        bool install(mpv_handle *handle) {
            if (handle == nullptr) {
                return false;
            }
            int r = mpv_stream_cb_add_ro(handle, SCHEME, nullptr, openFn);
            if (r < 0) {
                LOG_W("torrent", "player: protocol not registered: %s", mpv_error_string(r));
                return false;
            }
            return true;
        }

        std::string addressOf(int streamId) {
            return std::string(SCHEME) + "://" + std::to_string(streamId);
        }

        int idOf(const std::string &address) {
            std::string prefix = std::string(SCHEME) + "://";
            if (address.compare(0, prefix.size(), prefix) != 0 || address.size() == prefix.size()
                || address.size() > prefix.size() + 9) {
                return -1;
            }
            int id = 0;
            for (size_t i = prefix.size(); i < address.size(); i++) {
                if (address[i] < '0' || address[i] > '9') {
                    return -1;
                }
                id = id * 10 + (address[i] - '0');
            }
            return id;
        }
    }
}
