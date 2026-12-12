#include "file_pick.h"

#include <algorithm>
#include <initializer_list>

namespace torrent {

    namespace {
        std::string lower(std::string s) {
            for (char &c: s) {
                if (c >= 'A' && c <= 'Z') {
                    c = (char) (c - 'A' + 'a');
                }
            }
            return s;
        }

        std::string extensionOf(const std::string &path) {
            size_t slash = path.find_last_of('/');
            size_t dot = path.find_last_of('.');
            if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
                return "";
            }
            return lower(path.substr(dot + 1));
        }

        std::string baseName(const std::string &path) {
            size_t slash = path.find_last_of('/');
            return slash == std::string::npos ? path : path.substr(slash + 1);
        }

        std::string dirName(const std::string &path) {
            size_t slash = path.find_last_of('/');
            return slash == std::string::npos ? "" : path.substr(0, slash);
        }

        std::string stem(const std::string &name) {
            size_t dot = name.find_last_of('.');
            return dot == std::string::npos ? name : name.substr(0, dot);
        }

        bool isDigit(char c) { return c >= '0' && c <= '9'; }

        bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

        // digits at s[i...] (at most `most`); i moves past them; -1 when none
        int readNumber(const std::string &s, size_t &i, size_t most) {
            size_t start = i;
            int n = 0;
            while (i < s.size() && isDigit(s[i]) && i - start < most) {
                n = n * 10 + (s[i] - '0');
                i++;
            }
            if (i == start || (i < s.size() && isDigit(s[i]))) {
                i = start;
                return -1;
            }
            return n;
        }

        bool separator(char c) { return c == ' ' || c == '.' || c == '_' || c == '-'; }

        void addEpisode(std::vector<std::pair<int, int>> &out, int season, int episode) {
            std::pair<int, int> p{season, episode};
            if (episode > 0 && std::find(out.begin(), out.end(), p) == out.end() && out.size() < 64) {
                out.push_back(p);
            }
        }

        // "s01e02", "s1.e2", "s01e01e02", "s01e01-e03", "s01e01-03" in a lower-case name
        void sxxexx(const std::string &s, std::vector<std::pair<int, int>> &out) {
            for (size_t i = 0; i + 3 < s.size(); i++) {
                if (s[i] != 's' || (i > 0 && isAlpha(s[i - 1]))) {
                    continue;
                }
                size_t j = i + 1;
                int season = readNumber(s, j, 2);
                if (season < 0) {
                    continue;
                }
                if (j < s.size() && separator(s[j]) && j + 1 < s.size() && s[j + 1] == 'e') {
                    j++;
                }
                if (j >= s.size() || s[j] != 'e') {
                    continue;
                }
                j++;
                int first = readNumber(s, j, 3);
                if (first < 0) {
                    continue;
                }
                addEpisode(out, season, first);
                int last = first;
                // more episodes: "e02", "-e03", "-03"
                while (j < s.size()) {
                    size_t k = j;
                    bool range = false;
                    if (s[k] == '-') {
                        range = true;
                        k++;
                    } else if (separator(s[k])) {
                        k++;
                    }
                    if (k < s.size() && s[k] == 'e') {
                        k++;
                    } else if (!range) {
                        break;
                    }
                    int next = readNumber(s, k, 3);
                    if (next < 0 || next <= last || next - last > 30) {
                        break;
                    }
                    for (int e = range ? last + 1 : next; e <= next; e++) {
                        addEpisode(out, season, e);
                    }
                    last = next;
                    j = k;
                }
            }
        }

        // "1x02" (not "1920x1080", not "x264" / "x265" after a number such as "5.1x264")
        void nxnn(const std::string &s, std::vector<std::pair<int, int>> &out) {
            for (size_t i = 0; i < s.size(); i++) {
                if (!isDigit(s[i]) || (i > 0 && (isDigit(s[i - 1]) || isAlpha(s[i - 1])))) {
                    continue;
                }
                if (i >= 2 && s[i - 1] == '.' && isDigit(s[i - 2])) {
                    continue;   // "5.1x..." (audio channels)
                }
                size_t j = i;
                int season = readNumber(s, j, 2);
                if (season < 0 || j >= s.size() || s[j] != 'x') {
                    continue;
                }
                j++;
                size_t k = j;
                int episode = readNumber(s, k, 3);
                if (episode < 0 || k - j < 2 || episode == 264 || episode == 265) {
                    continue;
                }
                if (k < s.size() && isAlpha(s[k])) {
                    continue;
                }
                addEpisode(out, season, episode);
            }
        }

        // the number after one of `words` ("season 1", "sezon 2", "episode 3", "bölüm 4", "ep05", "e05")
        int numberAfter(const std::string &s, std::initializer_list<const char *> words) {
            for (const char *word: words) {
                std::string w = word;
                size_t at = 0;
                while ((at = s.find(w, at)) != std::string::npos) {
                    bool wordStart = at == 0 || !isAlpha(s[at - 1]);
                    size_t j = at + w.size();
                    while (j < s.size() && separator(s[j])) {
                        j++;
                    }
                    int n = wordStart ? readNumber(s, j, 3) : -1;
                    if (n >= 0) {
                        return n;
                    }
                    at += w.size();
                }
            }
            return -1;
        }

        // "1. bölüm", "1.bolum" (Turkish: the number comes first)
        int numberBefore(const std::string &s, std::initializer_list<const char *> words) {
            for (const char *word: words) {
                std::string w = word;
                size_t at = 0;
                while ((at = s.find(w, at)) != std::string::npos) {
                    size_t j = at;
                    while (j > 0 && separator(s[j - 1])) {
                        j--;
                    }
                    size_t end = j;
                    while (j > 0 && isDigit(s[j - 1]) && end - j < 3) {
                        j--;
                    }
                    if (j < end && (j == 0 || !isDigit(s[j - 1]))) {
                        size_t k = j;
                        int n = readNumber(s, k, 3);
                        if (n >= 0) {
                            return n;
                        }
                    }
                    at += w.size();
                }
            }
            return -1;
        }

        // a season folder: "season 1", "season.01", "s01", "sezon 1", "1. sezon"
        int seasonOfFolder(const std::string &folder) {
            std::string f = lower(folder);
            int n = numberAfter(f, {"season", "sezon"});
            if (n >= 0) {
                return n;
            }
            n = numberBefore(f, {"sezon"});
            if (n >= 0) {
                return n;
            }
            size_t i = 0;
            if (f.size() >= 2 && f[0] == 's') {
                i = 1;
                int s = readNumber(f, i, 2);
                if (s >= 0 && i == f.size()) {
                    return s;
                }
            }
            return -1;
        }

        // the episode a file name says without a season: "e02", "ep02", "episode 2", "bölüm 2", "2. bölüm", " - 02 "
        int episodeOnly(const std::string &name) {
            int n = numberAfter(name, {"episode", "ep", "e", "bolum", "b\xC3\xB6l\xC3\xBCm"});
            if (n > 0) {
                return n;
            }
            n = numberBefore(name, {"bolum", "b\xC3\xB6l\xC3\xBCm"});
            if (n > 0) {
                return n;
            }
            // " - 02 " / " - 02." (a common way to number episodes in a season folder)
            size_t at = name.find(" - ");
            while (at != std::string::npos) {
                size_t j = at + 3;
                int e = readNumber(name, j, 3);
                if (e > 0 && (j == name.size() || name[j] == ' ' || name[j] == '.')) {
                    return e;
                }
                at = name.find(" - ", at + 3);
            }
            return -1;
        }

        std::vector<std::string> components(const std::string &path) {
            std::vector<std::string> out;
            size_t start = 0;
            while (start <= path.size()) {
                size_t end = path.find('/', start);
                if (end == std::string::npos) {
                    end = path.size();
                }
                out.push_back(path.substr(start, end - start));
                start = end + 1;
            }
            return out;
        }
    }

    bool isVideo(const std::string &path) {
        static const char *const EXT[] = {"mkv", "mp4", "m4v", "avi", "mov", "ts", "m2ts", "mts", "webm", "wmv", "mpg",
                                          "mpeg", "flv", "ogv", "vob", "3gp", "divx"};
        std::string e = extensionOf(path);
        for (const char *x: EXT) {
            if (e == x) {
                return true;
            }
        }
        return false;
    }

    bool isSubtitle(const std::string &path) {
        static const char *const EXT[] = {"srt", "ass", "ssa", "vtt", "sub", "idx", "smi"};
        std::string e = extensionOf(path);
        for (const char *x: EXT) {
            if (e == x) {
                return true;
            }
        }
        return false;
    }

    bool isExtra(const std::string &path) {
        std::string p = lower(path);
        static const char *const WORDS[] = {"sample", "trailer", "featurette", "extras", "behind the scenes",
                                            "behind.the.scenes", "deleted scenes", "deleted.scenes", "bonus"};
        for (const char *w: WORDS) {
            size_t at = p.find(w);
            while (at != std::string::npos) {
                size_t end = at + std::char_traits<char>::length(w);
                bool start = at == 0 || !isAlpha(p[at - 1]);
                bool stop = end >= p.size() || !isAlpha(p[end]);
                if (start && stop) {
                    return true;
                }
                at = p.find(w, at + 1);
            }
        }
        return false;
    }

    std::vector<std::pair<int, int>> episodesIn(const std::string &path) {
        std::vector<std::pair<int, int>> out;
        std::vector<std::string> parts = components(path);
        std::string name = lower(stem(parts.back()));
        sxxexx(name, out);
        if (out.empty()) {
            nxnn(name, out);
        }
        if (out.empty()) {
            int season = numberAfter(name, {"season", "sezon"});
            int episode = numberAfter(name, {"episode", "bolum", "b\xC3\xB6l\xC3\xBCm"});
            if (season >= 0 && episode > 0) {
                addEpisode(out, season, episode);
            }
        }
        if (out.empty()) {
            // a season folder and an episode in the file name
            int season = -1;
            for (size_t i = parts.size() - 1; i-- > 0 && season < 0;) {
                season = seasonOfFolder(parts[i]);
                if (season < 0) {
                    // "Show.S02.1080p/..." : a folder with a season mark among other words
                    std::string f = lower(parts[i]);
                    for (size_t k = 0; k + 2 < f.size() && season < 0; k++) {
                        if (f[k] == 's' && (k == 0 || separator(f[k - 1]))) {
                            size_t j = k + 1;
                            int s = readNumber(f, j, 2);
                            if (s >= 0 && (j == f.size() || separator(f[j]))) {
                                season = s;
                            }
                        }
                    }
                }
            }
            int episode = season >= 0 ? episodeOnly(name) : -1;
            if (season >= 0 && episode > 0) {
                addEpisode(out, season, episode);
            }
        }
        return out;
    }

    Choice choose(const std::vector<FileEntry> &files, const Want &want) {
        Choice c;
        auto playable = [&files](int i) {
            return i >= 0 && (size_t) i < files.size() && !files[(size_t) i].pad && isVideo(files[(size_t) i].path);
        };
        if (playable(want.fileIdx)) {
            c.index = want.fileIdx;
            c.reason = Choice::Reason::SourceIndex;
            return c;
        }
        if (!want.filename.empty()) {
            std::string wanted = lower(baseName(want.filename));
            int found = -1;
            int matches = 0;
            for (size_t i = 0; i < files.size(); i++) {
                if (playable((int) i) && lower(baseName(files[i].path)) == wanted) {
                    found = (int) i;
                    matches++;
                }
            }
            if (matches == 1) {
                c.index = found;
                c.reason = Choice::Reason::SourceName;
                return c;
            }
        }
        // the videos that are not samples / extras (all videos when every one is)
        std::vector<int> videos;
        for (size_t i = 0; i < files.size(); i++) {
            if (playable((int) i) && !isExtra(files[i].path)) {
                videos.push_back((int) i);
            }
        }
        if (videos.empty()) {
            for (size_t i = 0; i < files.size(); i++) {
                if (playable((int) i)) {
                    videos.push_back((int) i);
                }
            }
        }
        if (videos.empty()) {
            return c;   // NoVideo
        }
        auto largest = [&files](const std::vector<int> &list) {
            int best = list[0];
            for (int i: list) {
                if (files[(size_t) i].size > files[(size_t) best].size) {
                    best = i;
                }
            }
            return best;
        };
        if (want.episode > 0) {
            std::vector<int> matching;
            for (int i: videos) {
                for (const auto &e: episodesIn(files[(size_t) i].path)) {
                    if (e.first == want.season && e.second == want.episode) {
                        matching.push_back(i);
                        break;
                    }
                }
            }
            if (!matching.empty()) {
                c.index = largest(matching);
                c.reason = Choice::Reason::Episode;
                return c;
            }
            if (videos.size() == 1) {
                c.index = videos[0];   // a torrent of this one episode, its name says nothing about it
                c.reason = Choice::Reason::Largest;
                return c;
            }
            c.reason = Choice::Reason::EpisodeMissing;   // never another episode in its place
            return c;
        }
        c.index = largest(videos);
        c.reason = Choice::Reason::Largest;
        return c;
    }

    std::vector<int> subtitlesFor(const std::vector<FileEntry> &files, int index) {
        std::vector<int> out;
        if (index < 0 || (size_t) index >= files.size()) {
            return out;
        }
        const std::string &video = files[(size_t) index].path;
        std::string dir = lower(dirName(video));
        std::string videoStem = lower(stem(baseName(video)));
        std::vector<std::pair<int, int>> videoEpisodes = episodesIn(video);
        int videosHere = 0;
        for (const auto &f: files) {
            if (!f.pad && isVideo(f.path) && !isExtra(f.path) && lower(dirName(f.path)) == dir) {
                videosHere++;
            }
        }
        for (size_t i = 0; i < files.size(); i++) {
            const std::string &p = files[i].path;
            if (files[i].pad || !isSubtitle(p)) {
                continue;
            }
            std::string subDir = lower(dirName(p));
            bool near = subDir == dir;
            std::string below = dir.empty() ? subDir : (subDir.size() > dir.size() + 1
                                                        && subDir.compare(0, dir.size() + 1, dir + "/") == 0
                                                        ? subDir.substr(dir.size() + 1) : "");
            bool subsFolder = !below.empty() && (below.compare(0, 4, "subs") == 0 || below.compare(0, 9, "subtitles") == 0
                                                 || below.compare(0, 9, "altyazi") == 0);
            if (!near && !subsFolder) {
                continue;
            }
            // RARBG-style "Subs/<video name>/2_English.srt": the folder names the video
            bool namesVideo = below.find(videoStem) != std::string::npos
                              || lower(stem(baseName(p))).find(videoStem) != std::string::npos;
            std::vector<std::pair<int, int>> subEpisodes = episodesIn(p);
            bool sameEpisode = false;
            for (const auto &e: subEpisodes) {
                sameEpisode |= std::find(videoEpisodes.begin(), videoEpisodes.end(), e) != videoEpisodes.end();
            }
            if (namesVideo || sameEpisode || (subEpisodes.empty() && videosHere <= 1)) {
                out.push_back((int) i);
            }
        }
        return out;
    }
}
