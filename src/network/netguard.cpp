// NG25: see netguard.h.

#include "netguard.h"

#include <algorithm>
#include <mutex>
#include <vector>

namespace netguard {

    namespace {
        std::mutex lock;
        std::vector<Flag> held;
        std::atomic<unsigned> opens{0};
    }

    void streamOpening() {
        std::lock_guard<std::mutex> g(lock);
        opens.fetch_add(1);
        for (auto &f: held) {
            f->store(true);
        }
    }

    unsigned generation() { return opens.load(); }

    Hold::Hold(Flag flag, unsigned since) : flag(std::move(flag)) {
        std::lock_guard<std::mutex> g(lock);
        if (opens.load() != since) {
            this->flag->store(true);
        }
        held.push_back(this->flag);
    }

    Hold::~Hold() {
        std::lock_guard<std::mutex> g(lock);
        held.erase(std::remove(held.begin(), held.end(), flag), held.end());
    }
}
