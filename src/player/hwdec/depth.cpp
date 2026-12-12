#include "depth.h"

#include <cstdio>

#include "hwdec_core.h"

namespace hwdec {

    namespace {
        constexpr int MIN_PICTURES = 200, MIN_REFERENCES = 5;   // a test that saw less says too little
    }

    std::string DepthRecord::text() const {
        char b[160];
        snprintf(b, sizeof(b), "v7-decoder-depth version=%d firmware=%s neo=%d pictures=%d references=%d proven=%u\n",
                 version, firmware.c_str(), neo ? 1 : 0, pictures, references, proven);
        return b;
    }

    DepthRecord DepthRecord::parse(const std::string &text) {
        DepthRecord r;
        char firmware[16] = {};
        int neo = 0, end = 0;
        if (text.size() < 200
            && sscanf(text.c_str(), "v7-decoder-depth version=%d firmware=%15[0-9.] neo=%d pictures=%d references=%d "
                                    "proven=%u%n", &r.version, firmware, &neo, &r.pictures, &r.references, &r.proven,
                      &end) == 6
            && text.find_first_not_of("\r\n", (size_t) end) == std::string::npos && (neo == 0 || neo == 1)) {
            r.firmware = firmware;
            r.neo = neo == 1;
            return r;
        }
        return DepthRecord();
    }

    namespace {
        bool valid(const DepthRecord &r, const std::string &firmware, bool neo) {
            return r.version == DEPTH_TEST_VERSION && !firmware.empty() && r.firmware == firmware && r.neo == neo
                   && r.pictures >= MIN_PICTURES && r.references >= MIN_REFERENCES && r.proven >= 1
                   && r.proven <= MAX_DEPTH;
        }
    }

    unsigned provenDepth(const DepthRecord &r, const std::string &firmware, bool neo) {
        return valid(r, firmware, neo) ? r.proven : 1;
    }

    int provenReferences(const DepthRecord &r, const std::string &firmware, bool neo) {
        return valid(r, firmware, neo) ? r.references : 0;
    }
}
