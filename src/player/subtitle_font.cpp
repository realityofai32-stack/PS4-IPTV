#include "subtitle_font.h"

#include "../platform/fs.h"

namespace subfont {

    namespace {
        const char *const SOURCES[] = {"V7Subtitles.ttf", "Inter-SemiBold.ttf"};
        const size_t MAX_FONT_BYTES = 8u * 1024 * 1024;
        const char *const EXTRA_FONTS[] = {"Inter-Regular.ttf", "DejaVuSans.ttf", "InstrumentSerif-Regular.ttf"};
    }

    Result install(const std::string &fontsDir, const std::string &mpvDir, const std::string &version) {
        Result r;
        std::string src;
        int64_t size = -1;
        for (const char *name: SOURCES) {
            std::string path = fs::join(fontsDir, name);
            size = fs::fileSize(path);
            if (size > 0) {
                src = path;
                r.source = name;
                break;
            }
        }
        if (src.empty()) {
            r.error = "no subtitle font in the package";
            return r;
        }
        // NG16-FIX1: the subtitle style's other fonts (player/subtitle_style.h): mpv loads <config-dir>/fonts/ into
        // libass. Copied when missing or of another size; a missing one only makes that choice use the default font.
        {
            const std::string dir = fs::join(mpvDir, "fonts");
            fs::ensureDir(dir);
            for (const char *name: EXTRA_FONTS) {
                const std::string from = fs::join(fontsDir, name), to = fs::join(dir, name);
                const int64_t n = fs::fileSize(from);
                if (n <= 0 || fs::fileSize(to) == n) {
                    continue;
                }
                std::string data, err;
                if (fs::readFile(from, data, MAX_FONT_BYTES, &err) && (int64_t) data.size() == n) {
                    fs::writeFileReplace(to, data, &err);
                }
            }
        }
        std::string dst = fs::join(mpvDir, "subfont.ttf");
        std::string markerPath = fs::join(mpvDir, "subfont.id");
        std::string marker = r.source + " " + std::to_string((long long) size) + " " + version + "\n";
        std::string current;
        bool upToDate = fs::fileSize(dst) == size && fs::readFile(markerPath, current, 4096) && current == marker;
        if (upToDate) {
            r.ok = true;
            return r;
        }
        std::string font;
        if (!fs::readFile(src, font, MAX_FONT_BYTES, &r.error) || (int64_t) font.size() != size
            || !fs::writeFileReplace(dst, font, &r.error)) {
            if (r.error.empty()) {
                r.error = "short read";
            }
            return r;
        }
        // the marker last: an interrupted copy is repeated at the next start
        fs::writeFileReplace(markerPath, marker, nullptr);
        r.installed = true;
        r.ok = true;
        return r;
    }
}
