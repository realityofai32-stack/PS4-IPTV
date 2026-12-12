#include <algorithm>

#include "subtitle_files.h"
#include "../platform/fs.h"
#include "tracks.h"

namespace {

    std::string lowerAscii(const std::string &s) {
        std::string out = s;
        for (char &c: out) {
            if (c >= 'A' && c <= 'Z') {
                c = (char) (c - 'A' + 'a');
            }
        }
        return out;
    }

    // "Movie.tr.srt" -> "Movie.tr" ; "" when there is no extension
    std::string stem(const std::string &name) {
        size_t dot = name.rfind('.');
        return dot == std::string::npos || dot == 0 ? std::string() : name.substr(0, dot);
    }

    std::string extension(const std::string &name) {
        size_t dot = name.rfind('.');
        return dot == std::string::npos || dot + 1 >= name.size() ? std::string() : lowerAscii(name.substr(dot + 1));
    }
}

namespace subfiles {

    bool isPictureName(const std::string &fileName) {
        const std::string ext = extension(fileName);
        return (ext == "sup" || ext == "idx") && !stem(fileName).empty();
    }

    bool isSubtitleName(const std::string &fileName) {
        static const char *const EXTENSIONS[] = {"srt", "ass", "ssa", "vtt", "sub", "smi", "sami", "txt", "sup", "idx"};
        std::string ext = extension(fileName);
        for (const char *e: EXTENSIONS) {
            if (ext == e) {
                return !stem(fileName).empty();
            }
        }
        return false;
    }

    std::string languageOfTag(const std::string &tag) {
        if (tag.empty() || tag.size() > 24) {
            return "";
        }
        return tracks::isKnownLanguage(tag) ? tracks::normalizeLanguage(tag) : std::string();
    }

    std::vector<Sidecar> match(const std::string &videoName, const std::vector<std::string> &folderEntries) {
        std::vector<Sidecar> out;
        const std::string base = lowerAscii(stem(videoName));
        if (base.empty()) {
            return out;
        }
        // VobSub: an .idx names its pictures' .sub (same name); that .sub is not a subtitle file of its own
        std::vector<std::string> subStems;
        std::vector<std::string> idxStems;
        for (const auto &entry: folderEntries) {
            const std::string ext = extension(entry);
            if (ext == "sub") {
                subStems.push_back(lowerAscii(stem(entry)));
            } else if (ext == "idx") {
                idxStems.push_back(lowerAscii(stem(entry)));
            }
        }
        auto listed = [](const std::vector<std::string> &stems, const std::string &s) {
            return std::find(stems.begin(), stems.end(), s) != stems.end();
        };
        for (const auto &entry: folderEntries) {
            if (entry == videoName || !isSubtitleName(entry)) {
                continue;
            }
            const std::string ext = extension(entry);
            if ((ext == "sub" && listed(idxStems, lowerAscii(stem(entry))))
                || (ext == "idx" && !listed(subStems, lowerAscii(stem(entry))))) {
                continue;
            }
            const std::string subBase = lowerAscii(stem(entry));
            Sidecar s;
            s.name = entry;
            s.picture = isPictureName(entry);
            if (subBase == base) {
                s.exact = true;
            } else if (subBase.size() > base.size() + 1 && subBase.compare(0, base.size(), base) == 0
                       && subBase[base.size()] == '.') {
                // the tags after the video's name: "tr", "turkish.forced", "en.sdh"
                std::string rest = entry.substr(base.size() + 1, subBase.size() - base.size() - 1);
                size_t start = 0;
                while (start <= rest.size()) {
                    size_t dot = rest.find('.', start);
                    std::string tag = rest.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
                    std::string t = lowerAscii(tag);
                    if (t == "forced") {
                        s.forced = true;
                    } else if (t == "sdh" || t == "hi" || t == "cc") {
                        s.sdh = true;
                    } else if (s.lang.empty()) {
                        s.lang = languageOfTag(tag);
                    }
                    if (dot == std::string::npos) {
                        break;
                    }
                    start = dot + 1;
                }
            } else {
                continue;
            }
            out.push_back(std::move(s));
        }
        std::stable_sort(out.begin(), out.end(), [](const Sidecar &a, const Sidecar &b) {
            if (a.exact != b.exact) {
                return a.exact;
            }
            return a.name < b.name;
        });
        if (out.size() > MAX_SIDECARS) {
            out.resize(MAX_SIDECARS);
        }
        return out;
    }

    std::string languageOfName(const std::string &fileName) {
        std::vector<std::string> parts;
        size_t start = 0;
        for (size_t i = 0; i <= fileName.size(); i++) {
            if (i == fileName.size() || fileName[i] == '.' || fileName[i] == '_' || fileName[i] == ' ') {
                parts.push_back(fileName.substr(start, i - start));
                start = i + 1;
            }
        }
        // the tags between the first part and the extension, last first ("Film.tr.forced.srt")
        for (size_t i = parts.size() >= 2 ? parts.size() - 2 : 0; i >= 1 && i < parts.size(); i--) {
            const std::string lang = languageOfTag(parts[i]);
            if (!lang.empty()) {
                return lang;
            }
        }
        return "";
    }

    std::vector<DriveFile> onDrives(const std::vector<std::string> &roots, const std::vector<int> &numbers, size_t limit) {
        std::vector<DriveFile> out;
        for (size_t r = 0; r < roots.size(); r++) {
            std::vector<std::string> folders = {roots[r]};
            for (const auto &e: fs::listDir(roots[r])) {
                if (e.dir && (e.name == "Subtitles" || e.name == "subtitles" || e.name == "Altyazilar"
                              || e.name == "altyazilar" || e.name == "Altyaz\xC4\xB1lar")) {
                    folders.push_back(fs::join(roots[r], e.name));
                }
            }
            for (const auto &folder: folders) {
                for (const auto &e: fs::listDir(folder)) {
                    if (e.dir || e.name.empty() || e.name[0] == '.' || !isSubtitleName(e.name)) {
                        continue;   // "._name" files macOS leaves on a drive
                    }
                    const size_t dot = e.name.rfind('.');
                    const std::string ext = dot == std::string::npos ? "" : e.name.substr(dot + 1);
                    if (ext == "sub" || ext == "SUB") {
                        // a VobSub .sub is read through its .idx (listed itself); a text .sub is listed
                        bool idx = false;
                        for (const auto &o: fs::listDir(folder)) {
                            idx |= o.name == e.name.substr(0, dot) + ".idx" || o.name == e.name.substr(0, dot) + ".IDX";
                        }
                        if (idx) {
                            continue;
                        }
                    }
                    DriveFile f;
                    f.path = fs::join(folder, e.name);
                    f.name = e.name;
                    f.drive = r < numbers.size() ? numbers[r] : (int) r + 1;
                    f.lang = languageOfName(e.name);
                    f.mtime = e.mtime;
                    out.push_back(std::move(f));
                }
            }
        }
        std::stable_sort(out.begin(), out.end(), [](const DriveFile &a, const DriveFile &b) {
            return a.mtime != b.mtime ? a.mtime > b.mtime : a.name < b.name;
        });
        if (out.size() > limit) {
            out.resize(limit);
        }
        return out;
    }
}
