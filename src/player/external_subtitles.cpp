#include <algorithm>
#include <cstdio>

#include "external_subtitles.h"
#include "subtitle_files.h"
#include "subtitle_text.h"
#include "tracks.h"
#include "../platform/fs.h"

namespace {

    bool remote(const std::string &location) {
        auto starts = [&location](const char *p, size_t n) {
            if (location.size() < n) {
                return false;
            }
            for (size_t i = 0; i < n; i++) {
                char c = location[i];
                if (c >= 'A' && c <= 'Z') {
                    c = (char) (c - 'A' + 'a');
                }
                if (c != p[i]) {
                    return false;
                }
            }
            return true;
        };
        return starts("http://", 7) || starts("https://", 8);
    }

    std::string baseName(const std::string &path) {
        size_t slash = path.find_last_of('/');
        return slash == std::string::npos ? path : path.substr(slash + 1);
    }

    bool hexName(const std::string &name, std::string &stemExt) {
        // "<16 hex>.<ext>" or "<16 hex>.<ext>.tmp"
        if (name.size() < 18 || name[16] != '.') {
            return false;
        }
        for (size_t i = 0; i < 16; i++) {
            char c = name[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                return false;
            }
        }
        stemExt = name.substr(17);
        if (stemExt.size() > 4 && stemExt.compare(stemExt.size() - 4, 4, ".tmp") == 0) {
            stemExt = stemExt.substr(0, stemExt.size() - 4);
        }
        return stemExt == "srt" || stemExt == "vtt" || stemExt == "ass" || stemExt == "sub" || stemExt == "smi"
               || stemExt == "txt";
    }

    std::string lowerExtension(const std::string &path) {
        size_t dot = path.rfind('.');
        std::string ext = dot == std::string::npos ? std::string() : path.substr(dot + 1);
        for (char &c: ext) {
            if (c >= 'A' && c <= 'Z') {
                c = (char) (c - 'A' + 'a');
            }
        }
        return ext;
    }

    // the language a VobSub index names on its first "id: en, index: 0" line ("" when none)
    std::string vobSubLanguage(const std::string &idx) {
        for (size_t at = 0; at < idx.size();) {
            size_t nl = idx.find('\n', at);
            std::string line = idx.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
            if (line.compare(0, 4, "id: ") == 0) {
                size_t comma = line.find(',');
                return line.substr(4, comma == std::string::npos ? std::string::npos : comma - 4);
            }
            if (nl == std::string::npos) {
                break;
            }
            at = nl + 1;
        }
        return "";
    }

    // NG19: picture subtitles next to a local video (Blu-ray .sup, VobSub .idx + .sub): no text to convert, often
    // tens of MB, so they are only checked by their first bytes and mpv reads the original files
    bool loadPicture(const extsubs::Candidate &c, extsubs::Loaded &out, std::string &error) {
        std::string head;
        if (!fs::readHead(c.location, head, 16 * 1024)) {
            error = "unreadable";
            return false;
        }
        const std::string ext = lowerExtension(c.location);
        std::string fileLang;
        if (ext == "sup") {
            if (head.size() < 13 || head.compare(0, 2, "PG") != 0) {
                error = "not a Blu-ray subtitle file";
                return false;
            }
            out.format = "PGS";
        } else {
            size_t start = head.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
            if (head.compare(start, 19, "# VobSub index file") != 0) {
                error = "not a VobSub index";
                return false;
            }
            out.format = "VobSub";
            fileLang = vobSubLanguage(head);
        }
        out.path = c.location;
        out.title = extsubs::titleFor(c);
        out.charset = "pictures";
        int64_t size = fs::fileSize(c.location);
        out.bytes = size > 0 ? (size_t) size : head.size();
        if (tracks::isKnownLanguage(c.lang)) {
            out.lang = tracks::normalizeLanguage(c.lang);
        } else if (tracks::isKnownLanguage(fileLang)) {
            out.lang = tracks::normalizeLanguage(fileLang);
        }
        return true;
    }
}

namespace extsubs {

    const char *originName(Origin origin) {
        switch (origin) {
            case Origin::Sidecar:
                return "file";
            case Origin::Server:
                return "server";
            case Origin::Stream:
                return "stream";
            case Origin::Rescued:
                return "rescued";
            case Origin::Drive:
                return "USB";
            default:
                return "add-on";
        }
    }

    std::string cacheName(const std::string &location, const std::string &extension) {
        uint64_t h = 1469598103934665603ull;   // FNV-1a 64
        for (unsigned char c: location) {
            h ^= c;
            h *= 1099511628211ull;
        }
        char buf[17];
        snprintf(buf, sizeof(buf), "%016llx", (unsigned long long) h);
        return std::string(buf) + "." + (extension.empty() ? "srt" : extension);
    }

    std::string titleFor(const Candidate &c) {
        if (!c.label.empty()) {
            return c.label;
        }
        return c.origin == Origin::Sidecar ? baseName(c.location) : std::string();
    }

    std::vector<std::string> languageOrder(const std::string &picked, const std::string &subtitleLanguage,
                                           const std::string &audioLanguage, const std::string &uiLanguage) {
        std::vector<std::string> out;
        for (const std::string &l: {picked == "off" ? std::string() : picked, subtitleLanguage, audioLanguage,
                                    uiLanguage, std::string("eng")}) {
            std::string code = tracks::normalizeLanguage(l);
            if (!code.empty() && std::find(out.begin(), out.end(), code) == out.end()) {
                out.push_back(code);
            }
        }
        return out;
    }

    std::vector<Candidate> preferred(std::vector<Candidate> candidates, const std::vector<std::string> &languages,
                                     size_t limit) {
        std::vector<std::string> wanted;
        for (const auto &l: languages) {
            std::string code = tracks::normalizeLanguage(l);
            if (!code.empty() && std::find(wanted.begin(), wanted.end(), code) == wanted.end()) {
                wanted.push_back(code);
            }
        }
        auto rank = [&wanted](const Candidate &c) {
            std::string code = tracks::normalizeLanguage(c.lang);
            auto at = std::find(wanted.begin(), wanted.end(), code);
            return at == wanted.end() || code.empty() ? wanted.size() : (size_t) (at - wanted.begin());
        };
        std::stable_sort(candidates.begin(), candidates.end(), [&rank](const Candidate &a, const Candidate &b) {
            return rank(a) < rank(b);
        });
        if (candidates.size() > limit) {
            candidates.resize(limit);
        }
        return candidates;
    }

    void trimCache(const std::string &cacheDir, size_t maxFiles, int64_t maxBytes) {
        struct File {
            std::string name;
            int64_t size;
            int64_t mtime;
        };
        std::vector<File> files;
        int64_t total = 0;
        for (const auto &e: fs::listDir(cacheDir)) {
            std::string ext;
            if (e.dir || !hexName(e.name, ext)) {
                continue;
            }
            files.push_back({e.name, e.size, e.mtime});
            total += e.size;
        }
        std::sort(files.begin(), files.end(), [](const File &a, const File &b) {
            return a.mtime != b.mtime ? a.mtime < b.mtime : a.name < b.name;
        });
        size_t count = files.size();
        for (const auto &f: files) {
            if (count <= maxFiles && total <= maxBytes) {
                break;
            }
            if (fs::removeFile(fs::join(cacheDir, f.name))) {
                count--;
                total -= f.size;
            }
        }
    }

    bool load(const Candidate &c, const std::string &cacheDir, const Fetch &fetch, const CancelToken &cancel,
              Loaded &out, std::string &error) {
        out = Loaded();
        const bool isRemote = remote(c.location);
        if (!isRemote && subfiles::isPictureName(c.location)) {
            return loadPicture(c, out, error);
        }
        std::string bytes;
        if (isRemote) {
            if (!fetch) {
                error = "no downloader";
                return false;
            }
            if (!fetch(c.location, c.userAgent, bytes, error, cancel)) {
                if (error.empty()) {
                    error = "download failed";
                }
                return false;
            }
        } else {
            std::string readError;
            if (!fs::readFile(c.location, bytes, subtext::MAX_BYTES, &readError)) {
                // the file layer's text may name the folder: only say what kind of failure it was
                error = fs::fileSize(c.location) > (int64_t) subtext::MAX_BYTES ? "too large" : "unreadable";
                return false;
            }
        }
        if (cancel.canceled()) {
            error = "canceled";
            return false;
        }
        out.bytes = bytes.size();
        subtext::Result r = subtext::prepare(bytes, c.lang);
        if (!r.ok) {
            error = r.error;
            return false;
        }
        out.charset = subtext::charsetName(r.charset);
        out.format = subtext::formatName(r.format);
        out.title = titleFor(c);
        if (tracks::isKnownLanguage(c.lang)) {
            out.lang = tracks::normalizeLanguage(c.lang);
        } else {
            out.lang = subtext::guessLanguage(r.text);
            out.languageGuessed = !out.lang.empty();
        }
        if (!isRemote && !r.converted) {
            out.path = c.location;   // plain UTF-8 already: mpv reads the original
            return true;
        }
        std::string dirError;
        if (!fs::ensureDir(cacheDir, &dirError)) {
            error = "cache folder unavailable";
            return false;
        }
        trimCache(cacheDir, MAX_CACHE_FILES - 1, MAX_CACHE_BYTES - (int64_t) r.text.size());
        out.path = fs::join(cacheDir, cacheName(c.location, subtext::formatExtension(r.format)));
        std::string writeError;
        if (!fs::writeFileReplace(out.path, r.text, &writeError)) {
            error = "cache write failed";
            out.path.clear();
            return false;
        }
        out.converted = r.converted;
        return true;
    }
}
