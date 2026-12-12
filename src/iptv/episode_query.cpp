#include <cctype>
#include <cstdlib>
#include <vector>

#include "episode_query.h"

namespace epquery {

    namespace {

        // a whole number of 1..3 digits (0 when not)
        int number(const std::string &s) {
            if (s.empty() || s.size() > 3) {
                return 0;
            }
            for (char c: s) {
                if (!isdigit((unsigned char) c)) {
                    return 0;
                }
            }
            return atoi(s.c_str());
        }

        // lower-case ASCII; Turkish letters of the words used here folded: "ö" -> "o", "ü" -> "u", "İ"/"ı" -> "i"
        std::string fold(const std::string &w) {
            std::string out;
            for (size_t i = 0; i < w.size(); i++) {
                unsigned char c = (unsigned char) w[i];
                if (c == 0xC3 && i + 1 < w.size()) {
                    unsigned char d = (unsigned char) w[i + 1];
                    out += d == 0xB6 || d == 0x96 ? 'o' : d == 0xBC || d == 0x9C ? 'u' : '?';
                    i++;
                } else if (c == 0xC4 && i + 1 < w.size()) {
                    unsigned char d = (unsigned char) w[i + 1];
                    out += d == 0xB1 || d == 0xB0 ? 'i' : '?';
                    i++;
                } else {
                    out += (char) tolower(c);
                }
            }
            return out;
        }

        // "s01e03" / "1x03" -> season, episode; "s01" -> season
        bool code(const std::string &w, int &season, int &episode) {
            size_t e = w.find('e');
            if (w.size() >= 2 && w[0] == 's' && e != std::string::npos && e > 1) {
                int s = number(w.substr(1, e - 1));
                int ep = number(w.substr(e + 1));
                if (s > 0 && ep > 0) {
                    season = s;
                    episode = ep;
                    return true;
                }
            }
            size_t x = w.find('x');
            if (x != std::string::npos && x > 0) {
                int s = number(w.substr(0, x));
                int ep = number(w.substr(x + 1));
                if (s > 0 && ep > 0 && x <= 2) {
                    season = s;
                    episode = ep;
                    return true;
                }
            }
            if (w.size() >= 2 && w[0] == 's' && number(w.substr(1)) > 0) {
                season = number(w.substr(1));
                episode = 0;
                return true;
            }
            return false;
        }

        bool isSeasonWord(const std::string &w) {
            return w == "season" || w == "sezon" || w == "staffel" || w == "saison" || w == "temporada";
        }

        bool isEpisodeWord(const std::string &w) {
            return w == "episode" || w == "bolum" || w == "ep" || w == "folge" || w == "episodio";
        }
    }

    Query parse(const std::string &text) {
        // words, separators and a trailing "." of "1." dropped
        std::vector<std::string> raw, w;
        std::string cur;
        for (char c: text + " ") {
            if (c == ' ' || c == '\t' || c == ',' || c == '-' || c == ':' || c == '_') {
                if (!cur.empty()) {
                    raw.push_back(cur);
                    std::string f = fold(cur);
                    while (!f.empty() && f.back() == '.') {
                        f.pop_back();
                    }
                    w.push_back(f);
                    cur.clear();
                }
            } else {
                cur += c;
            }
        }
        Query q;
        size_t n = w.size();
        size_t cut = n;   // words before this are the title
        int season = 0, episode = 0;
        if (n >= 2 && code(w[n - 1], season, episode)) {
            cut = n - 1;   // "s01e03", "1x03", or a season alone ("s02")
        } else if (n >= 3 && w[n - 1].size() >= 2 && w[n - 1][0] == 'e' && number(w[n - 1].substr(1)) > 0
                   && w[n - 2].size() >= 2 && w[n - 2][0] == 's' && number(w[n - 2].substr(1)) > 0) {
            season = number(w[n - 2].substr(1));
            episode = number(w[n - 1].substr(1));
            cut = n - 2;
        } else {
            // "season 2 episode 3" / "sezon 2 bolum 3" / "2 sezon 3 bolum" (from "2. sezon 3. bölüm")
            for (size_t i = 1; i < n; i++) {
                if (isSeasonWord(w[i]) && i + 1 < n && number(w[i + 1]) > 0) {
                    season = number(w[i + 1]);
                    cut = i;
                    if (i + 3 < n && isEpisodeWord(w[i + 2]) && number(w[i + 3]) > 0) {
                        episode = number(w[i + 3]);
                    }
                    break;
                }
                if (number(w[i]) > 0 && i + 1 < n && isSeasonWord(w[i + 1])) {
                    season = number(w[i]);
                    cut = i;
                    if (i + 3 < n && number(w[i + 2]) > 0 && isEpisodeWord(w[i + 3])) {
                        episode = number(w[i + 2]);
                    }
                    break;
                }
            }
        }
        if (cut == 0 || season <= 0) {
            q.title = text;
            // trimmed
            size_t b = q.title.find_first_not_of(" \t");
            size_t e = q.title.find_last_not_of(" \t");
            q.title = b == std::string::npos ? "" : q.title.substr(b, e - b + 1);
            return q;
        }
        for (size_t i = 0; i < cut; i++) {
            q.title += (i ? " " : "") + raw[i];
        }
        q.season = season;
        q.episode = episode;
        return q;
    }
}
