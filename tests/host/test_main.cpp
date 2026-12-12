#include "check.h"

#include <cstdlib>
#include <cstring>

// PS4IPTV_TEST_FILTER=a,b: only the tests whose names contain one of these (targeted runs while iterating)
static bool selected(const char *name) {
    const char *filter = std::getenv("PS4IPTV_TEST_FILTER");
    if (filter == nullptr || *filter == 0) {
        return true;
    }
    std::string all = filter;
    for (size_t at = 0; at <= all.size();) {
        size_t end = all.find(',', at);
        std::string part = all.substr(at, end == std::string::npos ? std::string::npos : end - at);
        if (!part.empty() && std::strstr(name, part.c_str()) != nullptr) {
            return true;
        }
        if (end == std::string::npos) {
            break;
        }
        at = end + 1;
    }
    return false;
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // a crash still shows the test it happened in
    auto &r = check::Registry::get();
    for (auto &t: r.tests) {
        if (!selected(t.first)) {
            continue;
        }
        int before = r.failures.load();
        t.second();
        std::printf("%s %s\n", r.failures == before ? "ok  " : "FAIL", t.first);
    }
    std::printf("%d checks, %d failures\n", r.checks.load(), r.failures.load());
    return r.failures == 0 ? 0 : 1;
}
