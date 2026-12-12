// NG25, host tests: Matroska films made in memory, in each layout V7 met or can meet (tests of media/mkv_subscan.h and
// player/subtitle_check.h), and a Source over them.

#ifndef PS4IPTV_TESTS_MKV_TEST_WRITER_H
#define PS4IPTV_TESTS_MKV_TEST_WRITER_H

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "../../src/media/mkv_subscan.h"

namespace mkvtest {

    // ---- a small EBML writer
    inline std::string vsize(uint64_t n) {
        for (int len = 1; len <= 8; len++) {
            if (n < (1ull << (7 * len)) - 1) {
                std::string out((size_t) len, '\0');
                for (int i = len - 1; i >= 0; i--) {
                    out[(size_t) i] = (char) (n & 0xFF);
                    n >>= 8;
                }
                out[0] = (char) ((unsigned char) out[0] | (0x80 >> (len - 1)));
                return out;
            }
        }
        return "";
    }

    inline std::string idBytes(uint32_t id) {
        std::string out;
        for (int shift = 24; shift >= 0; shift -= 8) {
            if (out.empty() && ((id >> shift) & 0xFF) == 0) continue;
            out += (char) ((id >> shift) & 0xFF);
        }
        return out;
    }

    inline std::string el(uint32_t id, const std::string &payload) { return idBytes(id) + vsize(payload.size()) + payload; }

    inline std::string u(uint32_t id, uint64_t v, int bytes = 0) {
        std::string p;
        do {
            p.insert(p.begin(), (char) (v & 0xFF));
            v >>= 8;
        } while (v);
        while ((int) p.size() < bytes) p.insert(p.begin(), '\0');
        return el(id, p);
    }

    inline std::string f8(uint32_t id, double v) {
        uint64_t b;
        std::memcpy(&b, &v, 8);
        std::string p(8, '\0');
        for (int i = 7; i >= 0; i--) {
            p[(size_t) i] = (char) (b & 0xFF);
            b >>= 8;
        }
        return el(id, p);
    }

    inline std::string block(int track, int16_t rel, bool key, const std::string &payload) {
        std::string b = vsize((uint64_t) track).substr(0);   // a track number is a vint like a size
        b += (char) ((rel >> 8) & 0xFF);
        b += (char) (rel & 0xFF);
        b += (char) (key ? 0x80 : 0x00);
        return b + payload;
    }

    enum class Layout { InPlace, AtStart, AtEnd, Empty, Undeclared };

    struct Film {
        Layout layout = Layout::InPlace;
        bool groups = true;          // subtitles in BlockGroups with a duration (else SimpleBlocks)
        bool subCues = true;         // Cues list the subtitle tracks
        bool ass = false;            // the Turkish track is S_TEXT/ASS
        bool stripped = false;       // the Turkish track uses header stripping ("Sa" removed from every line)
        // the Turkish track is zlib-compressed (ContentCompAlgo 0): the caller gives the compressor (a test that has
        // zlib: the host unit tests do not)
        std::string (*zlib)(const std::string &) = nullptr;
        bool noEnglish = false;      // the English track is declared but has no block (and no Cues entry)
        int seconds = 600;           // film length, clusters of 5 s
        size_t videoBytes = 40000;   // per video block (2 a second)
    };

    struct Made {
        std::string bytes;
        int turLines = 0, engLines = 0;
    };

    inline const char *ASS_HEADER = "[Script Info]\nScriptType: v4.00+\n\n[V4+ Styles]\nFormat: Name, Fontname, Fontsize\n"
                             "Style: Default,Arial,20\n\n[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, "
                             "MarginR, MarginV, Effect, Text\n";

    // Turkish line i at 7 + 11 i s, English at 9 + 13 i s (both while the film lasts)
    inline std::string turText(int i) { return "Satır " + std::to_string(i) + " ğüşıöç"; }

    inline std::string engText(int i) { return "Line " + std::to_string(i); }

    inline Made make(const Film &f) {
        Made m;
        const int TUR = 3, ENG = 4;
        const int turTrackNo = f.layout == Layout::Undeclared ? 7 : TUR;
        const int engTrackNo = f.layout == Layout::Undeclared ? 8 : ENG;
        struct Sub {
            int track;
            int ms;
            std::string payload;
            int durMs;
        };
        std::vector<Sub> subs;
        for (int i = 0; 7 + 11 * i < f.seconds - 3; i++) {
            std::string text = turText(i);
            if (f.ass) {
                text = std::to_string(i) + ",0,Default,,0,0,0,," + text;
            }
            if (f.zlib) {
                text = f.zlib(text);
            }
            if (f.stripped) {
                text = text.substr(2);   // "Sa" is in the track's ContentCompSettings
            }
            subs.push_back({turTrackNo, (7 + 11 * i) * 1000, text, 2500});
            m.turLines++;
        }
        for (int i = 0; !f.noEnglish && 9 + 13 * i < f.seconds - 3; i++) {
            subs.push_back({engTrackNo, (9 + 13 * i) * 1000, engText(i), 2000});
            m.engLines++;
        }
        if (f.layout == Layout::Empty) {
            subs.clear();
            m.turLines = m.engLines = 0;
        }
        auto subBlock = [&](const Sub &s, int64_t clusterMs) {
            const int16_t rel = (int16_t) (s.ms - clusterMs);
            if (f.groups) {
                return el(0xA0, el(0xA1, block(s.track, rel, true, s.payload)) + u(0x9B, (uint64_t) s.durMs));
            }
            return el(0xA3, block(s.track, rel, true, s.payload));
        };
        // the film's clusters: 5 s each, video blocks every 0.5 s; in-place subtitles in theirs
        std::vector<std::string> clusters;
        std::vector<int64_t> clusterMs;
        const std::string video(f.videoBytes, 'v');
        for (int c = 0; c * 5 < f.seconds; c++) {
            const int64_t tc = c * 5000;
            std::string body = u(0xE7, (uint64_t) tc);
            for (int k = 0; k < 10; k++) {
                const int ms = (int) tc + k * 500;
                body += el(0xA3, block(1, (int16_t) (k * 500), k == 0, video));
                if (f.layout == Layout::InPlace || f.layout == Layout::Undeclared) {
                    for (const auto &s: subs) {
                        if (s.ms >= ms && s.ms < ms + 500) body += subBlock(s, tc);
                    }
                }
            }
            clusters.push_back(el(0x1F43B675, body));
            clusterMs.push_back(tc);
        }
        // moved text: clusters of subtitles only, one per 30 s of text times (rel fits an int16)
        std::vector<std::string> moved;
        std::vector<int64_t> movedMs;
        if (f.layout == Layout::AtStart || f.layout == Layout::AtEnd) {
            for (int64_t tc = 0; tc < (int64_t) f.seconds * 1000; tc += 30000) {
                std::string body = u(0xE7, (uint64_t) tc);
                bool any = false;
                for (const auto &s: subs) {
                    if (s.ms >= tc && s.ms < tc + 30000) {
                        body += subBlock(s, tc);
                        any = true;
                    }
                }
                if (any) {
                    moved.push_back(el(0x1F43B675, body));
                    movedMs.push_back(tc);
                }
            }
        }
        std::vector<std::string> order;
        std::vector<int64_t> orderMs;
        std::vector<bool> orderMoved;
        auto addAll = [&](const std::vector<std::string> &v, const std::vector<int64_t> &ms, bool mv) {
            for (size_t i = 0; i < v.size(); i++) {
                order.push_back(v[i]);
                orderMs.push_back(ms[i]);
                orderMoved.push_back(mv);
            }
        };
        if (f.layout == Layout::AtStart) addAll(moved, movedMs, true);
        addAll(clusters, clusterMs, false);
        if (f.layout == Layout::AtEnd) addAll(moved, movedMs, true);

        // header parts (sizes do not depend on positions except the SeekHead / Cues, written with fixed widths)
        std::string tur = u(0xD7, TUR) + u(0x83, 17) + el(0x86, f.ass ? "S_TEXT/ASS" : "S_TEXT/UTF8")
                          + el(0x22B59C, "tur") + el(0x536E, "Türkçe");
        if (f.ass) tur += el(0x63A2, ASS_HEADER);
        if (f.zlib) tur += el(0x6D80, el(0x6240, el(0x5034, u(0x4254, 0))));
        if (f.stripped) tur += el(0x6D80, el(0x6240, u(0x5033, 0) + el(0x5034, u(0x4254, 3) + el(0x4255, "Sa"))));
        const std::string tracks = el(0x1654AE6B,
                el(0xAE, u(0xD7, 1) + u(0x83, 1) + el(0x86, "V_MPEG4/ISO/AVC"))
                + el(0xAE, u(0xD7, 2) + u(0x83, 2) + el(0x86, "A_AC3") + el(0x22B59C, "tur"))
                + el(0xAE, tur)
                + el(0xAE, u(0xD7, ENG) + u(0x83, 17) + el(0x86, "S_TEXT/UTF8") + el(0x22B59C, "eng")
                           + el(0x536E, "İngilizce")));
        const std::string info = el(0x1549A966, u(0x2AD7B1, 1000000) + f8(0x4489, f.seconds * 1000.0)
                                                + el(0x4D80, "V7 test writer"));
        auto seekHead = [&](uint64_t infoPos, uint64_t tracksPos, uint64_t cuesPos) {
            return el(0x114D9B74,
                      el(0x4DBB, el(0x53AB, idBytes(0x1549A966)) + u(0x53AC, infoPos, 8))
                      + el(0x4DBB, el(0x53AB, idBytes(0x1654AE6B)) + u(0x53AC, tracksPos, 8))
                      + el(0x4DBB, el(0x53AB, idBytes(0x1C53BB6B)) + u(0x53AC, cuesPos, 8)));
        };
        const size_t shLen = seekHead(0, 0, 0).size();
        const uint64_t infoPos = shLen, tracksPos = infoPos + info.size(), clustersPos = tracksPos + tracks.size();
        std::string body;
        std::vector<uint64_t> positions;
        for (const auto &c: order) {
            positions.push_back(clustersPos + body.size());
            body += c;
        }
        std::string cues;
        for (size_t i = 0; i < order.size(); i++) {
            if (!orderMoved[i]) {
                cues += el(0xBB, u(0xB3, (uint64_t) orderMs[i]) + el(0xB7, u(0xF7, 1) + u(0xF1, positions[i], 8)));
            }
        }
        if (f.subCues) {
            // as mkvmerge: an entry per subtitle block, at its cluster
            for (const auto &s: subs) {
                for (size_t i = 0; i < order.size(); i++) {
                    const bool here = (orderMoved[i] && s.ms >= orderMs[i] && s.ms < orderMs[i] + 30000)
                                      || (!orderMoved[i] && f.layout != Layout::AtStart && f.layout != Layout::AtEnd
                                          && s.ms >= orderMs[i] && s.ms < orderMs[i] + 5000);
                    if (here) {
                        cues += el(0xBB, u(0xB3, (uint64_t) s.ms)
                                         + el(0xB7, u(0xF7, (uint64_t) s.track) + u(0xF1, positions[i], 8)));
                        break;
                    }
                }
            }
        }
        const std::string cuesEl = el(0x1C53BB6B, cues);
        const uint64_t cuesPos = clustersPos + body.size();
        const std::string segment = seekHead(infoPos, tracksPos, cuesPos) + info + tracks + body + cuesEl;
        const std::string ebml = el(0x1A45DFA3, u(0x4286, 1) + el(0x4282, "matroska") + u(0x4287, 4) + u(0x4285, 2));
        m.bytes = ebml + el(0x18538067, segment);
        return m;
    }

    class Memory : public mkvscan::Source {
    public:
        explicit Memory(const std::string &bytes) : bytes(bytes) {}

        bool read(int64_t pos, size_t len, std::string &out, std::string &error) override {
            reads++;
            if (failAfter >= 0 && reads > failAfter) {
                error = "HTTP 403";
                return false;
            }
            if (pos >= (int64_t) bytes.size()) {
                out.clear();
                return true;
            }
            out = bytes.substr((size_t) pos, len);
            return true;
        }

        int64_t size() override { return (int64_t) bytes.size(); }

        const std::string &bytes;
        int reads = 0;
        int failAfter = -1;
    };

}

#endif // PS4IPTV_TESTS_MKV_TEST_WRITER_H
