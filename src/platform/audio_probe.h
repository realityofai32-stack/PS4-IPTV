// Used by the isolated console lab. The player uses its normal mpv/SDL path.
#pragma once

#include <functional>
#include <string>

namespace audioprobe {
    struct Result {
        bool passed = false;
        std::string detail;
    };

    bool validFormat(unsigned id);
    Result run(unsigned id, const std::function<bool(const std::string &)> &trace);
}
