// Size checks on the console. The distribution's SHA256SUMS.txt covers all media on a host.
#pragma once

#include "../../platform/fs.h"

#include <string>
#include <vector>

namespace bench::media {
    struct File {
        const char *name;
        int64_t bytes;
    };

    inline constexpr File files[] = {
#include "media_files.inc"
    };

    struct Preflight {
        std::vector<std::string> missing;
        std::vector<std::string> wrongSize;

        size_t problems() const { return missing.size() + wrongSize.size(); }

        std::string issue(const std::string &file) const {
            const std::string folder = file == "ng3f-hls/master.m3u8" ? "ng3f-hls/" : "";
            auto belongs = [&](const std::string &path) {
                return path == file || (!folder.empty() && path.compare(0, folder.size(), folder) == 0);
            };
            for (const std::string &path: missing) {
                if (belongs(path)) return "missing: " + path;
            }
            for (const std::string &path: wrongSize) {
                if (belongs(path)) return "wrong file size: " + path;
            }
            return "";
        }
    };

    inline Preflight inspect(const std::string &dir) {
        Preflight result;
        for (const File &file: files) {
            const std::string path = fs::join(dir, file.name);
            const int64_t bytes = fs::fileSize(path);
            if (bytes < 0 || fs::isDir(path)) {
                result.missing.emplace_back(file.name);
            } else if (bytes != file.bytes) {
                result.wrongSize.emplace_back(file.name);
            }
        }
        return result;
    }
}
