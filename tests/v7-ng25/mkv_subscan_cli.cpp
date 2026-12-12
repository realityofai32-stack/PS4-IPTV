// NG25, PC: V7's Matroska subtitle scan (src/media/mkv_subscan.h) on a local file, with the app's limits.
//   mkv_subscan_cli <file.mkv> [<out dir>]     prints the log line; writes each collected track as <out dir>/<n>.srt|ass
#include <cstdio>
#include <fstream>
#include <string>

#include "../../src/media/mkv_subscan.h"

namespace {
    class FileSource : public mkvscan::Source {
    public:
        explicit FileSource(const char *path) : f(path, std::ios::binary) {
            f.seekg(0, std::ios::end);
            total = f ? (int64_t) f.tellg() : -1;
        }

        bool read(int64_t pos, size_t len, std::string &out, std::string &error) override {
            if (!f) {
                error = "cannot open";
                return false;
            }
            out.assign(len, '\0');
            f.clear();
            f.seekg(pos);
            f.read(&out[0], (std::streamsize) len);
            out.resize((size_t) f.gcount());
            return true;
        }

        int64_t size() override { return total; }

    private:
        std::ifstream f;
        int64_t total = -1;
    };
}

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <file.mkv> [<out dir>]\n", argv[0]);
        return 2;
    }
    FileSource src(argv[1]);
    const mkvscan::Result r = mkvscan::scan(src, mkvscan::Limits(), nullptr);
    std::printf("%s\n", r.summary().c_str());
    if (argc > 2) {
        for (const auto &t: r.tracks) {
            std::string ext;
            const std::string file = mkvscan::subtitleFile(t, ext);
            if (file.empty()) continue;
            const std::string path = std::string(argv[2]) + "/" + std::to_string(t.number) + "." + ext;
            std::ofstream(path, std::ios::binary) << file;
            std::printf("wrote %s (%zu lines)\n", path.c_str(), t.lines.size());
        }
    }
    return r.matroska ? 0 : 1;
}
