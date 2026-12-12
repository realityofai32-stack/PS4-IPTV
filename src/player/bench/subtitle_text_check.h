// NG19-FIX1 (Validation): the subtitle text mpv decoded (its sub-text property, UTF-8) against the lines the
// validation file holds. A wrong code page or a broken conversion shows as another text: NG19 only measured how long
// some text was on screen, which mojibake would also have passed.

#ifndef PS4IPTV_PLAYER_BENCH_SUBTITLE_TEXT_CHECK_H
#define PS4IPTV_PLAYER_BENCH_SUBTITLE_TEXT_CHECK_H

#include <algorithm>
#include <string>
#include <vector>

namespace bench {

    // tests/v7-ng19/make_media.sh: ng19-film-pgs-1080p24.smi (Windows-1254), each line shown twice in 25 s. On the PC
    // the console's mpv 0.34.1 returns exactly these after V7's conversion (build/v7-ng19fix1-work/validation).
    inline const std::vector<std::string> &samiCues() {
        static const std::vector<std::string> cues = {
                "\xC5\x9Eimdi de\xC4\x9Fil, \xC4\xB0stanbul'a gidiyoruz.",              // Şimdi değil, İstanbul'a gidiyoruz.
                "\xC3\x87\xC4\xB1\xC4\x9F d\xC3\xBC\xC5\x9Ft\xC3\xBC: a\xC4\x9F" "a\xC3\xA7lar, \xC3\xB6\xC4\x9Fle "
                "g\xC3\xBCne\xC5\x9Fi.",                                                    // Çığ düştü: ağaçlar, öğle güneşi.
                "I\xC5\x9F\xC4\xB1k s\xC3\xB6nd\xC3\xBC m\xC3\xBC? G\xC3\xB6zl\xC3\xBC\xC4\x9F\xC3\xBCm nerede?",  // Işık söndü mü? Gözlüğüm nerede?
                "\xC4\xB0yi geceler, sevgili dinleyiciler."};                           // İyi geceler, sevgili dinleyiciler.
        return cues;
    }

    struct TextCheck {
        int matched = 0;          // expected lines seen exactly
        int other = 0;            // seen texts that are none of them (blank ones aside)
        std::string firstOther;   // the first of those, for the report
    };

    inline TextCheck checkTexts(const std::vector<std::string> &seen, const std::vector<std::string> &expected) {
        TextCheck t;
        std::vector<bool> found(expected.size(), false);
        for (const std::string &s: seen) {
            // blank: whitespace, or the no-break space SAMI writes between lines (&nbsp;)
            std::string rest = s;
            for (const char *blank: {" ", "\t", "\r", "\n", "\xC2\xA0"}) {
                for (size_t p; (p = rest.find(blank)) != std::string::npos;) rest.erase(p, std::string(blank).size());
            }
            if (rest.empty()) {
                continue;
            }
            const auto it = std::find(expected.begin(), expected.end(), s);
            if (it == expected.end()) {
                if (t.other++ == 0) {
                    t.firstOther = s.substr(0, 80);
                }
                continue;
            }
            found[(size_t) (it - expected.begin())] = true;
        }
        t.matched = (int) std::count(found.begin(), found.end(), true);
        return t;
    }
}

#endif // PS4IPTV_PLAYER_BENCH_SUBTITLE_TEXT_CHECK_H
