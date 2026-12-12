#include "image_scheduler.h"

#include <algorithm>

namespace images {

    Scheduler::Scheduler() : cfg(Config()) {}

    void Scheduler::want(const std::vector<std::string> &urls, double now) {
        // drop the previous queue: what scrolled away is no longer wanted
        for (const auto &u: queue) {
            auto it = items.find(u);
            if (it != items.end() && it->second.state == State::Queued) {
                if (it->second.failures > 0) {
                    // NG28: a retry that scrolled away before its turn keeps its count (the back-off stays bounded)
                    it->second.state = State::Failed;
                    it->second.retryAt = now;
                } else {
                    items.erase(it);
                }
            }
        }
        queue.clear();
        for (const auto &u: urls) {
            if (u.empty() || queue.size() >= cfg.maxQueue) {
                continue;
            }
            Item &item = items[u];
            if (item.state == State::Queued || item.state == State::Loading || item.state == State::Ready) {
                continue;   // duplicate in this list, in flight, or done
            }
            if (item.state == State::Failed && (item.retryAt < 0 || now < item.retryAt)) {
                continue;
            }
            item.state = State::Queued;
            queue.push_back(u);
        }
    }

    std::string Scheduler::next() {
        if (loading >= cfg.maxInFlight || queue.empty()) {
            return "";
        }
        std::string u = queue.front();
        queue.pop_front();
        items[u].state = State::Loading;
        loading++;
        return u;
    }

    void Scheduler::finished(const std::string &url, Result result, double now) {
        auto it = items.find(url);
        if (it == items.end() || it->second.state != State::Loading) {
            return;
        }
        loading--;
        Item &item = it->second;
        if (result == Result::Ok) {
            item.state = State::Ready;
            item.failures = 0;
        } else if (result == Result::Permanent) {
            item.state = State::Failed;
            item.retryAt = -1;
        } else {
            item.state = State::Failed;
            const size_t n = (size_t) item.failures++;
            item.retryAt = now + (n < cfg.quickRetries.size() ? cfg.quickRetries[n] : cfg.retryAfter);
        }
    }

    int Scheduler::retryFailed() {
        int n = 0;
        for (auto it = items.begin(); it != items.end();) {
            if (it->second.state == State::Failed) {
                it = items.erase(it);
                n++;
            } else {
                ++it;
            }
        }
        return n;
    }

    std::vector<std::string> Scheduler::unwanted(const std::vector<std::string> &urls) const {
        std::vector<std::string> out;
        if (loading == 0) {
            return out;
        }
        for (const auto &kv: items) {
            if (kv.second.state == State::Loading && std::find(urls.begin(), urls.end(), kv.first) == urls.end()) {
                out.push_back(kv.first);
            }
        }
        return out;
    }

    void Scheduler::cancel(const std::string &url) {
        auto it = items.find(url);
        if (it != items.end() && it->second.state == State::Loading) {
            loading--;
            if (it->second.failures > 0) {
                it->second.state = State::Failed;   // its retry count stays (bounded back-off)
                it->second.retryAt = 0;
            } else {
                items.erase(it);
            }
        }
    }

    int Scheduler::failures(const std::string &url) const {
        auto it = items.find(url);
        return it == items.end() ? 0 : it->second.failures;
    }

    Scheduler::State Scheduler::state(const std::string &url) const {
        auto it = items.find(url);
        return it == items.end() ? State::Unknown : it->second.state;
    }

    void Scheduler::forget(const std::string &url) {
        auto it = items.find(url);
        if (it != items.end() && it->second.state == State::Ready) {
            items.erase(it);
        }
    }

    void Scheduler::reset() {
        queue.clear();
        for (auto it = items.begin(); it != items.end();) {
            if (it->second.state == State::Loading) {
                ++it;
            } else {
                it = items.erase(it);
            }
        }
    }
}
