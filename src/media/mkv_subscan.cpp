// NG25: Matroska subtitle placement and text (mkv_subscan.h). A port of tests/v7-ng24/mkv_subprobe.py's scan with
// bounded reads, plus the collection of a moved track's text.

#include "mkv_subscan.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>

#if __has_include(<zlib.h>)
#include <zlib.h>
#define V7_MKVSCAN_ZLIB 1
#else
#define V7_MKVSCAN_ZLIB 0
#endif

namespace mkvscan {

    namespace {

        constexpr uint32_t ID_EBML = 0x1A45DFA3, ID_DOCTYPE = 0x4282, ID_SEGMENT = 0x18538067, ID_SEEKHEAD = 0x114D9B74,
                ID_SEEK = 0x4DBB, ID_SEEKID = 0x53AB, ID_SEEKPOSITION = 0x53AC, ID_INFO = 0x1549A966,
                ID_TIMECODESCALE = 0x2AD7B1, ID_DURATION = 0x4489, ID_MUXINGAPP = 0x4D80, ID_WRITINGAPP = 0x5741,
                ID_TRACKS = 0x1654AE6B, ID_TRACKENTRY = 0xAE, ID_TRACKNUMBER = 0xD7, ID_TRACKTYPE = 0x83,
                ID_CODECID = 0x86, ID_CODECPRIVATE = 0x63A2, ID_LANGUAGE = 0x22B59C, ID_LANGUAGEIETF = 0x22B59D,
                ID_NAME = 0x536E, ID_CONTENTENCODINGS = 0x6D80, ID_CONTENTENCODING = 0x6240, ID_CE_TYPE = 0x5033,
                ID_CONTENTCOMPRESSION = 0x5034, ID_CC_ALGO = 0x4254, ID_CC_SETTINGS = 0x4255,
                ID_CONTENTENCRYPTION = 0x5035, ID_CUES = 0x1C53BB6B, ID_CUEPOINT = 0xBB, ID_CUETIME = 0xB3,
                ID_CUETRACKPOSITIONS = 0xB7, ID_CUETRACK = 0xF7, ID_CUECLUSTERPOSITION = 0xF1,
                ID_CLUSTER = 0x1F43B675, ID_TIMECODE = 0xE7, ID_SIMPLEBLOCK = 0xA3, ID_BLOCKGROUP = 0xA0,
                ID_BLOCK = 0xA1, ID_BLOCKDURATION = 0x9B, ID_CRC32 = 0xBF, ID_VOID = 0xEC;

        constexpr int TYPE_VIDEO = 1, TYPE_SUBTITLE = 17;

        // the Segment's top-level elements: a cluster of unknown size ends where one of these starts
        bool topLevel(uint32_t id) {
            return id == ID_CLUSTER || id == ID_CUES || id == ID_SEEKHEAD || id == ID_INFO || id == ID_TRACKS
                   || id == 0x1254C367 /* Tags */ || id == 0x1941A469 /* Attachments */ || id == 0x1043A770
                   /* Chapters */ || id == ID_EBML || id == ID_SEGMENT;
        }

        bool clusterChild(uint32_t id) {
            return id == ID_TIMECODE || id == ID_SIMPLEBLOCK || id == ID_BLOCKGROUP || id == ID_CRC32 || id == ID_VOID
                   || id == 0xA7 /* Position */ || id == 0xAB /* PrevSize */ || id == 0xAF /* EncryptedBlock */
                   || id == 0x5854 /* SilentTracks */;
        }

        // the file, read in ranges; what was read stays until `keep` bytes are held
        class Reader {
        public:
            Reader(Source &source, const Limits &limits, const std::function<bool()> &canceled, Result &result)
                    : source(source), limits(limits), canceled(canceled), result(result) {}

            int64_t size() {
                const int64_t s = source.size();
                return s >= 0 ? s : knownSize;
            }

            // read ahead this much at the next miss
            void ahead(size_t bytes) { readAhead = std::max<size_t>(bytes, 64 * 1024); }

            // makes [pos, pos + len) available (fewer at the end of the file); false: a read failed, was refused or
            // canceled (stopped is then set)
            bool need(int64_t pos, size_t len) {
                if (pos < 0) {
                    return false;
                }
                const int64_t total = size();
                for (const auto &r: ranges) {
                    const int64_t rEnd = r.pos + (int64_t) r.data.size();
                    if (pos >= r.pos && (pos + (int64_t) len <= rEnd || (pos < rEnd && total > 0 && rEnd >= total))) {
                        return true;   // all of it, or all there is before the end of the file
                    }
                }
                if (total > 0 && pos >= total) {
                    return false;
                }
                if (stopped || failed) {
                    return false;
                }
                if (canceled && canceled()) {
                    stopped = true;
                    result.error = "stopped";
                    return false;
                }
                if (result.reads >= limits.maxReads) {
                    result.truncated = true;
                    stopped = true;
                    return false;
                }
                // a range holding the start of what is wanted grows by what is missing (nothing is read twice, and the
                // bytes stay in one piece for the parser)
                Range *grow = nullptr;
                for (auto &r: ranges) {
                    // within it, or just after it (a skipped block's payload ran past its end)
                    if (pos >= r.pos && pos <= r.pos + (int64_t) r.data.size() + (int64_t) GAP_MAX) {
                        grow = &r;
                    }
                }
                if (grow && grow->data.size() + std::max(len, readAhead) > GROW_MAX) {
                    grow = nullptr;   // a long run read in order: a new range from pos (its overlap is small)
                }
                const int64_t from = grow ? grow->pos + (int64_t) grow->data.size() : pos;
                size_t want = std::max((size_t) (pos + (int64_t) len - from), readAhead);
                if (total > 0 && from + (int64_t) want > total) {
                    want = (size_t) (total - from);
                }
                std::string data, error;
                result.reads++;
                if (!source.read(from, want, data, error)) {
                    failed = true;
                    result.error = error.empty() ? "a read failed" : error;
                    return false;
                }
                result.bytesRead += data.size();
                if (data.size() < want) {
                    knownSize = from + (int64_t) data.size();   // the end of the file
                }
                held += data.size();
                if (grow) {
                    Range moved{grow->pos, std::move(grow->data)};
                    moved.data += data;
                    ranges.erase(ranges.begin() + (grow - ranges.data()));
                    ranges.push_back(std::move(moved));   // the newest last: kept longest
                } else {
                    ranges.push_back({pos, std::move(data)});
                }
                while (held > KEEP && ranges.size() > 1) {
                    held -= ranges.front().data.size();
                    ranges.erase(ranges.begin());
                }
                const Range &r = ranges.back();
                return pos < r.pos + (int64_t) r.data.size();
            }

            // the bytes at pos (after need()): pointer and how many follow in the same range
            const uint8_t *at(int64_t pos, size_t &available) const {
                for (auto it = ranges.rbegin(); it != ranges.rend(); ++it) {
                    if (pos >= it->pos && pos < it->pos + (int64_t) it->data.size()) {
                        available = (size_t) (it->pos + (int64_t) it->data.size() - pos);
                        return (const uint8_t *) it->data.data() + (pos - it->pos);
                    }
                }
                available = 0;
                return nullptr;
            }

            bool bytes(int64_t pos, size_t len, std::string &out) {
                if (!need(pos, len)) {
                    return false;
                }
                size_t available = 0;
                const uint8_t *p = at(pos, available);
                if (p == nullptr || available < len) {
                    return false;
                }
                out.assign((const char *) p, len);
                return true;
            }

            bool ok() const { return !stopped && !failed; }

            bool stopped = false, failed = false;

        private:
            struct Range {
                int64_t pos;
                std::string data;
            };
            static constexpr size_t KEEP = 24u * 1024 * 1024;
            Source &source;
            const Limits &limits;
            const std::function<bool()> &canceled;
            Result &result;
            std::vector<Range> ranges;
            static constexpr size_t GROW_MAX = 6u * 1024 * 1024;   // a range grows to this, at most
            static constexpr size_t GAP_MAX = 256 * 1024;          // ... over a gap this long after its end
            size_t held = 0;
            size_t readAhead = 256 * 1024;
            int64_t knownSize = -1;
        };

        struct Elem {
            uint32_t id = 0;
            int64_t pos = 0;      // the header's start
            int64_t data = 0;     // the payload's start
            int64_t size = -1;    // -1: unknown size
            int64_t end = 0;      // data + size, or the parent's end for an unknown size
        };

        // an EBML variable-size integer at pos: value (marker kept for IDs), length
        bool vint(Reader &r, int64_t pos, bool keepMarker, uint64_t &value, int &length, bool &allOnes) {
            if (!r.need(pos, 8)) {
                return false;
            }
            size_t available = 0;
            const uint8_t *p = r.at(pos, available);
            if (p == nullptr || available == 0 || p[0] == 0) {
                return false;
            }
            length = 1;
            while (length <= 8 && !(p[0] & (0x80 >> (length - 1)))) {
                length++;
            }
            if (length > 8 || (size_t) length > available) {
                return false;
            }
            value = keepMarker ? p[0] : (uint64_t) (p[0] & (0xFF >> length));
            bool ones = (p[0] & (0xFF >> length)) == (0xFF >> length);
            for (int i = 1; i < length; i++) {
                value = (value << 8) | p[i];
                ones = ones && p[i] == 0xFF;
            }
            allOnes = ones;
            return true;
        }

        bool element(Reader &r, int64_t pos, int64_t parentEnd, Elem &e) {
            uint64_t id = 0, size = 0;
            int idLen = 0, sizeLen = 0;
            bool ones = false;
            if (!vint(r, pos, true, id, idLen, ones) || idLen > 4) {
                return false;
            }
            if (!vint(r, pos + idLen, false, size, sizeLen, ones)) {
                return false;
            }
            e.id = (uint32_t) id;
            e.pos = pos;
            e.data = pos + idLen + sizeLen;
            if (ones) {
                e.size = -1;
                e.end = parentEnd;
            } else {
                e.size = (int64_t) size;
                e.end = e.data + e.size;
                if (e.end < e.data) {
                    return false;
                }
            }
            return true;
        }

        bool readUint(Reader &r, const Elem &e, uint64_t &v) {
            if (e.size < 0 || e.size > 8) {
                return false;
            }
            std::string b;
            if (!r.bytes(e.data, (size_t) e.size, b)) {
                return false;
            }
            v = 0;
            for (unsigned char c: b) {
                v = (v << 8) | c;
            }
            return true;
        }

        bool readString(Reader &r, const Elem &e, std::string &s, size_t most = 4096) {
            if (e.size < 0 || (size_t) e.size > most) {
                return false;
            }
            if (!r.bytes(e.data, (size_t) e.size, s)) {
                return false;
            }
            const size_t nul = s.find('\0');
            if (nul != std::string::npos) {
                s.resize(nul);
            }
            return true;
        }

        bool readFloat(Reader &r, const Elem &e, double &v) {
            std::string b;
            if ((e.size != 4 && e.size != 8) || !r.bytes(e.data, (size_t) e.size, b)) {
                return false;
            }
            if (e.size == 4) {
                uint32_t u = 0;
                for (unsigned char c: b) u = (u << 8) | c;
                float f;
                std::memcpy(&f, &u, 4);
                v = f;
            } else {
                uint64_t u = 0;
                for (unsigned char c: b) u = (u << 8) | c;
                std::memcpy(&v, &u, 8);
            }
            return std::isfinite(v);
        }

        // the children of [start, end): calls f(e) for each; f returns false to stop. A child of unknown size takes
        // the rest of the parent (its own end is found by its reader).
        template<typename F>
        bool children(Reader &r, int64_t start, int64_t end, F f) {
            int64_t pos = start;
            while (pos < end) {
                Elem e;
                if (!element(r, pos, end, e)) {
                    return false;
                }
                if (!f(e)) {
                    return true;
                }
                if (e.size < 0) {
                    return true;
                }
                pos = e.end;
            }
            return true;
        }

        struct TrackInfo {
            int number = 0;
            int type = 0;
            Track sub;   // for subtitle tracks
        };

        struct Block {
            int64_t pos = 0;
            double time = 0;
            double duration = -1;
            std::string payload;
        };

        struct Collected {
            std::map<int64_t, Block> blocks;   // by file position (windows may overlap)
            std::set<int64_t> laced;
            size_t textBytes = 0;
        };

        struct Window {
            int64_t start = -1;
            int64_t end = -1;           // where the scan stopped (the next unread position)
            bool reachedEnd = false;    // up to the end of the Segment
        };

        class Scanner {
        public:
            Scanner(Source &source, const Limits &limits, const std::function<bool()> &canceled)
                    : limits(limits), reader(source, limits, canceled, result) {}

            Result run();

        private:
            const Limits &limits;
            Result result;
            Reader reader;
            int64_t s0 = 0, s1 = 0;              // the Segment's payload
            uint64_t tcScale = 1000000;
            int64_t firstCluster = -1;
            std::map<int, TrackInfo> tracks;     // by track number
            std::set<int> videoTracks;
            std::map<int, Collected> collected;  // subtitle track number -> its blocks met
            std::map<int, std::vector<std::pair<int64_t, double>>> subCues;   // track -> (cluster position, time)
            std::vector<std::pair<int64_t, double>> points;   // file position -> film time (video): Cues, blocks
            int64_t lastVideoPoint = INT64_MIN;
            double winFirst = NAN, winLast = NAN;   // the film times of the current window's video clusters
            bool clusterHasVideo = false;
            std::set<int> present;                  // subtitle tracks with a block in the current cluster
            std::vector<Window> windows;

            bool head();
            void parseInfo(const Elem &e);
            void parseTracks(const Elem &e);
            void parseCues(int64_t at);
            int64_t findCluster(int64_t at, int64_t limit);
            // scans clusters from a cluster at `start` until `budget` bytes are covered; onCluster(hasSub) after each
            Window scanFrom(int64_t start, size_t budget, const std::function<bool(const std::set<int> &)> &onCluster);
            void scanCluster(const Elem &c, int64_t stopAt, std::set<int> &subsHere);
            void block(int64_t pos, int64_t start, int64_t end, uint64_t clusterTc, double groupDuration, bool group);
            bool decode(const Track &t, std::string &payload);
            double timeAt(int64_t pos) const;
            void judge();
            void collectRun(Track &t);
            void finish();
            bool covered(int64_t pos) const;
        };

        bool Scanner::head() {
            reader.ahead(limits.headBytes);
            Elem ebml;
            if (!element(reader, 0, INT64_MAX, ebml) || ebml.id != ID_EBML || ebml.size < 0) {
                if (result.error.empty()) result.error = "not a Matroska file (no EBML header)";
                return false;
            }
            std::string docType;
            children(reader, ebml.data, ebml.end, [&](const Elem &e) {
                if (e.id == ID_DOCTYPE) readString(reader, e, docType, 64);
                return true;
            });
            if (docType != "matroska" && docType != "webm") {
                if (result.error.empty()) result.error = "not a Matroska file (DocType '" + docType + "')";
                return false;
            }
            Elem seg;
            if (!element(reader, ebml.end, INT64_MAX, seg) || seg.id != ID_SEGMENT) {
                if (result.error.empty()) result.error = "not a Matroska file (no Segment)";
                return false;
            }
            const int64_t total = reader.size();
            s0 = seg.data;
            s1 = seg.size < 0 ? (total > 0 ? total : INT64_MAX) : seg.end;
            if (total > 0 && s1 > total) {
                s1 = total;   // a cut file: what is there
            }
            result.matroska = true;
            int64_t infoAt = -1, tracksAt = -1, cuesAt = -1;
            bool infoSeen = false, tracksSeen = false;
            children(reader, s0, s1, [&](const Elem &e) {
                if (e.id == ID_SEEKHEAD) {
                    children(reader, e.data, e.end, [&](const Elem &s) {
                        if (s.id != ID_SEEK) return true;
                        uint64_t target = 0, pos = 0;
                        bool haveT = false, haveP = false;
                        children(reader, s.data, s.end, [&](const Elem &f) {
                            if (f.id == ID_SEEKID) {
                                std::string b;
                                if (f.size > 0 && f.size <= 4 && reader.bytes(f.data, (size_t) f.size, b)) {
                                    target = 0;
                                    for (unsigned char c: b) target = (target << 8) | c;
                                    haveT = true;
                                }
                            } else if (f.id == ID_SEEKPOSITION) {
                                haveP = readUint(reader, f, pos);
                            }
                            return true;
                        });
                        if (haveT && haveP) {
                            const int64_t at = s0 + (int64_t) pos;
                            if (target == ID_CUES) cuesAt = at;
                            else if (target == ID_TRACKS) tracksAt = at;
                            else if (target == ID_INFO) infoAt = at;
                        }
                        return true;
                    });
                } else if (e.id == ID_INFO) {
                    parseInfo(e);
                    infoSeen = true;
                } else if (e.id == ID_TRACKS) {
                    parseTracks(e);
                    tracksSeen = true;
                } else if (e.id == ID_CUES) {
                    cuesAt = e.pos;
                } else if (e.id == ID_CLUSTER) {
                    firstCluster = e.pos;
                    return false;
                }
                return reader.ok();
            });
            if (!reader.ok()) {
                return false;
            }
            Elem e;
            if (!infoSeen && infoAt >= 0 && element(reader, infoAt, s1, e) && e.id == ID_INFO) {
                parseInfo(e);
            }
            if (!tracksSeen && tracksAt >= 0 && element(reader, tracksAt, s1, e) && e.id == ID_TRACKS) {
                parseTracks(e);
                tracksSeen = true;
            }
            if (!tracksSeen) {
                if (result.error.empty()) result.error = "no Tracks element found";
                return false;
            }
            if (cuesAt >= 0) {
                parseCues(cuesAt);
            }
            return reader.ok();
        }

        void Scanner::parseInfo(const Elem &info) {
            double duration = 0;
            children(reader, info.data, info.end, [&](const Elem &e) {
                uint64_t v = 0;
                if (e.id == ID_TIMECODESCALE && readUint(reader, e, v) && v > 0) tcScale = v;
                else if (e.id == ID_DURATION) readFloat(reader, e, duration);
                else if (e.id == ID_MUXINGAPP) readString(reader, e, result.muxingApp, 256);
                else if (e.id == ID_WRITINGAPP) readString(reader, e, result.writingApp, 256);
                return true;
            });
            result.duration = duration > 0 ? duration * (double) tcScale / 1e9 : 0;
        }

        void Scanner::parseTracks(const Elem &list) {
            int order = 0;
            children(reader, list.data, list.end, [&](const Elem &te) {
                if (te.id != ID_TRACKENTRY) return true;
                TrackInfo ti;
                std::string lang = "eng", ietf;   // Language's default is "eng" (Matroska spec)
                children(reader, te.data, te.end, [&](const Elem &e) {
                    uint64_t v = 0;
                    if (e.id == ID_TRACKNUMBER && readUint(reader, e, v)) ti.number = (int) v;
                    else if (e.id == ID_TRACKTYPE && readUint(reader, e, v)) ti.type = (int) v;
                    else if (e.id == ID_CODECID) readString(reader, e, ti.sub.codec, 64);
                    else if (e.id == ID_LANGUAGE) readString(reader, e, lang, 32);
                    else if (e.id == ID_LANGUAGEIETF) readString(reader, e, ietf, 32);
                    else if (e.id == ID_NAME) readString(reader, e, ti.sub.name, 512);
                    else if (e.id == ID_CODECPRIVATE) readString(reader, e, ti.sub.codecPrivate, 256 * 1024);
                    else if (e.id == ID_CONTENTENCODINGS) {
                        children(reader, e.data, e.end, [&](const Elem &ce) {
                            if (ce.id != ID_CONTENTENCODING) return true;
                            uint64_t type = 0;
                            children(reader, ce.data, ce.end, [&](const Elem &f) {
                                uint64_t u = 0;
                                if (f.id == ID_CE_TYPE && readUint(reader, f, u)) type = u;
                                else if (f.id == ID_CONTENTENCRYPTION) ti.sub.encrypted = true;
                                else if (f.id == ID_CONTENTCOMPRESSION) {
                                    ti.sub.compression = 0;   // ContentCompAlgo's default: zlib
                                    children(reader, f.data, f.end, [&](const Elem &g) {
                                        uint64_t a = 0;
                                        if (g.id == ID_CC_ALGO && readUint(reader, g, a)) ti.sub.compression = (int) a;
                                        else if (g.id == ID_CC_SETTINGS) readString(reader, g, ti.sub.compSettings, 4096);
                                        return true;
                                    });
                                }
                                return true;
                            });
                            if (type == 1) ti.sub.encrypted = true;
                            return true;
                        });
                    }
                    return true;
                });
                if (ti.number <= 0) return true;
                ti.sub.number = ti.number;
                ti.sub.lang = !ietf.empty() ? ietf : lang;
                if (ti.type == TYPE_SUBTITLE) {
                    ti.sub.order = order++;
                }
                if (ti.type == TYPE_VIDEO) {
                    videoTracks.insert(ti.number);
                }
                tracks[ti.number] = ti;
                return true;
            });
        }

        void Scanner::parseCues(int64_t at) {
            reader.ahead(std::min<size_t>(limits.cuesBytes, 1024 * 1024));
            Elem cues;
            if (!element(reader, at, s1, cues) || cues.id != ID_CUES) {
                return;
            }
            const int64_t end = cues.size < 0 ? std::min<int64_t>(s1, at + (int64_t) limits.cuesBytes)
                                              : std::min<int64_t>(cues.end, at + (int64_t) limits.cuesBytes);
            reader.ahead(std::min<size_t>((size_t) std::max<int64_t>(0, end - at), limits.cuesBytes));
            const bool anyVideo = !videoTracks.empty();
            children(reader, cues.data, end, [&](const Elem &cp) {
                if (cp.id != ID_CUEPOINT) return true;
                if (cp.end > end) return false;   // beyond what Limits read
                uint64_t t = 0;
                bool haveT = false;
                std::vector<std::pair<int, int64_t>> entries;
                children(reader, cp.data, cp.end, [&](const Elem &e) {
                    if (e.id == ID_CUETIME) {
                        haveT = readUint(reader, e, t);
                    } else if (e.id == ID_CUETRACKPOSITIONS) {
                        uint64_t trk = 0, pos = 0;
                        bool a = false, b = false;
                        children(reader, e.data, e.end, [&](const Elem &f) {
                            if (f.id == ID_CUETRACK) a = readUint(reader, f, trk);
                            else if (f.id == ID_CUECLUSTERPOSITION) b = readUint(reader, f, pos);
                            return true;
                        });
                        if (a && b) entries.emplace_back((int) trk, s0 + (int64_t) pos);
                    }
                    return true;
                });
                if (!haveT) return true;
                const double seconds = (double) t * (double) tcScale / 1e9;
                result.cuePoints++;
                for (const auto &en: entries) {
                    auto it = tracks.find(en.first);
                    if (it != tracks.end() && it->second.type == TYPE_SUBTITLE) {
                        it->second.sub.cueEntries++;
                        subCues[en.first].emplace_back(en.second, seconds);
                    }
                    if (videoTracks.count(en.first) || !anyVideo) {
                        points.emplace_back(en.second, seconds);
                    }
                }
                return reader.ok();
            });
        }

        int64_t Scanner::findCluster(int64_t at, int64_t limit) {
            static const uint8_t magic[4] = {0x1F, 0x43, 0xB6, 0x75};
            int64_t pos = std::max(at, s0);
            const int64_t stop = std::min(s1, at + limit);
            reader.ahead(limits.windowBytes);   // a window's scan follows at what it finds
            while (pos < stop) {
                if (!reader.need(pos, 4)) {
                    return -1;
                }
                size_t available = 0;
                const uint8_t *p = reader.at(pos, available);
                if (p == nullptr || available < 4) {
                    return -1;
                }
                // a copy: the checks below may read, and a read may drop the range `p` points into
                const std::string chunk((const char *) p, (size_t) std::min<int64_t>((int64_t) available,
                                                                                      stop - pos + 3));
                for (size_t i = 0; i + 4 <= chunk.size(); i++) {
                    if (std::memcmp(chunk.data() + i, magic, 4) != 0) continue;
                    const int64_t cand = pos + (int64_t) i;
                    Elem c, first;
                    if (element(reader, cand, s1, c) && c.id == ID_CLUSTER && element(reader, c.data, c.end, first)
                        && (first.id == ID_TIMECODE || first.id == ID_CRC32)) {
                        return cand;
                    }
                    if (!reader.ok()) return -1;
                }
                if (chunk.size() < 4) break;
                pos += (int64_t) chunk.size() - 3;
            }
            return -1;
        }

        bool Scanner::decode(const Track &t, std::string &payload) {
            if (t.encrypted) {
                return false;
            }
            if (t.compression < 0) {
                return true;
            }
            if (t.compression == 3) {   // header stripping
                payload = t.compSettings + payload;
                return true;
            }
#if V7_MKVSCAN_ZLIB
            if (t.compression == 0) {
                z_stream z{};
                if (inflateInit(&z) != Z_OK) return false;
                std::string out;
                char buf[16384];
                z.next_in = (Bytef *) payload.data();
                z.avail_in = (uInt) payload.size();
                int rc = Z_OK;
                while (rc == Z_OK && out.size() < 1024 * 1024) {
                    z.next_out = (Bytef *) buf;
                    z.avail_out = sizeof(buf);
                    rc = inflate(&z, Z_NO_FLUSH);
                    out.append(buf, sizeof(buf) - z.avail_out);
                }
                inflateEnd(&z);
                if (rc != Z_STREAM_END) return false;
                payload.swap(out);
                return true;
            }
#endif
            return false;
        }

        void Scanner::block(int64_t pos, int64_t start, int64_t end, uint64_t clusterTc, double groupDuration,
                            bool group) {
            uint64_t tnum = 0;
            int len = 0;
            bool ones = false;
            if (!vint(reader, start, false, tnum, len, ones) || start + len + 3 > end) {
                result.malformed++;
                return;
            }
            std::string hdr;
            if (!reader.bytes(start + len, 3, hdr)) {
                return;
            }
            const int16_t rel = (int16_t) (((uint8_t) hdr[0] << 8) | (uint8_t) hdr[1]);
            const uint8_t flags = (uint8_t) hdr[2];
            const double time = ((double) clusterTc + rel) * (double) tcScale / 1e9;
            auto it = tracks.find((int) tnum);
            if (it == tracks.end()) {
                result.undeclared[(int) tnum]++;
                return;
            }
            if (it->second.type == TYPE_VIDEO) {
                clusterHasVideo = true;
                if (pos > lastVideoPoint + 512 * 1024 || pos < lastVideoPoint) {
                    points.emplace_back(pos, time);   // enough: a point now and then
                    lastVideoPoint = pos;
                }
                return;
            }
            if (it->second.type != TYPE_SUBTITLE) {
                return;
            }
            Track &t = it->second.sub;
            present.insert(t.number);
            Collected &c = collected[t.number];
            if (c.blocks.count(pos) || c.laced.count(pos)) {
                return;   // met before (windows overlap; a run is read again when collected)
            }
            t.met++;
            if ((flags >> 1) & 3) {
                t.note = "laced blocks (mpv drops them)";
                c.laced.insert(pos);
                return;
            }
            const int64_t payloadAt = start + len + 3;
            const size_t size = (size_t) std::max<int64_t>(0, end - payloadAt);
            Block b;
            b.pos = pos;
            b.time = time;
            b.duration = group ? groupDuration : -1;
            if (t.text() && size <= 64 * 1024 && c.textBytes + size <= limits.maxTextBytes) {
                if (!reader.bytes(payloadAt, size, b.payload)) {
                    return;
                }
                if (!decode(t, b.payload)) {
                    t.note = t.encrypted ? "encrypted" : "compressed in a way this build cannot read";
                    b.payload.clear();
                }
                c.textBytes += b.payload.size();
            }
            c.blocks.emplace(pos, std::move(b));
        }

        void Scanner::scanCluster(const Elem &c, int64_t stopAt, std::set<int> &subsHere) {
            uint64_t tc = 0;
            clusterHasVideo = false;
            present.clear();
            int64_t pos = c.data;
            const int64_t end = c.size < 0 ? s1 : std::min(c.end, s1);
            while (pos < end && reader.ok()) {
                if (pos > stopAt + 2 * 1024 * 1024) {
                    break;   // a very long cluster: what is left is not read
                }
                Elem e;
                if (!element(reader, pos, end, e) || e.size < 0) {
                    break;
                }
                if (c.size < 0 && !clusterChild(e.id)) {
                    break;   // the next top-level element: this cluster of unknown size ends here
                }
                if (e.id == ID_TIMECODE) {
                    readUint(reader, e, tc);
                } else if (e.id == ID_SIMPLEBLOCK) {
                    block(e.pos, e.data, e.end, tc, -1, false);
                } else if (e.id == ID_BLOCKGROUP) {
                    int64_t bs = -1, be = -1, bp = -1;
                    double dur = -1;
                    children(reader, e.data, e.end, [&](const Elem &g) {
                        uint64_t d = 0;
                        if (g.id == ID_BLOCK) {
                            bs = g.data;
                            be = g.end;
                            bp = g.pos;
                        } else if (g.id == ID_BLOCKDURATION && readUint(reader, g, d)) {
                            dur = (double) d * (double) tcScale / 1e9;
                        }
                        return true;
                    });
                    if (bs >= 0) {
                        block(bp, bs, be, tc, dur, true);
                    }
                }
                pos = e.end;
            }
            subsHere.insert(present.begin(), present.end());
            if (clusterHasVideo) {
                const double t = (double) tc * (double) tcScale / 1e9;
                winFirst = std::isnan(winFirst) ? t : std::min(winFirst, t);
                winLast = std::isnan(winLast) ? t : std::max(winLast, t);
            }
        }

        Window Scanner::scanFrom(int64_t start, size_t budget,
                                 const std::function<bool(const std::set<int> &)> &onCluster) {
            Window w;
            w.start = start;
            w.end = start;
            winFirst = winLast = NAN;
            const int64_t stopAt = start + (int64_t) budget;
            reader.ahead(std::min<size_t>(budget, limits.windowBytes));
            int64_t pos = start;
            while (pos < s1 && reader.ok()) {
                if (pos > stopAt) {
                    break;
                }
                Elem e;
                if (!element(reader, pos, s1, e)) {
                    break;
                }
                if (e.id != ID_CLUSTER) {
                    if (topLevel(e.id) || e.id == ID_VOID || e.id == ID_CRC32) {
                        if (e.size < 0) break;
                        pos = e.end;
                        w.end = pos;
                        continue;
                    }
                    break;   // not Matroska any more
                }
                std::set<int> here;
                scanCluster(e, stopAt, here);
                if (e.size < 0) {
                    // the next top-level element: find the next cluster from here
                    const int64_t next = findCluster(e.data + 1, (int64_t) budget);
                    pos = next < 0 ? s1 : next;
                } else {
                    pos = e.end;
                }
                w.end = pos;
                if (onCluster && !onCluster(here)) {
                    break;
                }
            }
            w.reachedEnd = pos >= s1;
            if (!std::isnan(winFirst)) {
                // the window's film time: its clusters' times, and the last one's length (about the step between)
                result.filmSecondsRead += winLast - winFirst + 5;
            }
            windows.push_back(w);
            return w;
        }

        bool Scanner::covered(int64_t pos) const {
            for (const auto &w: windows) {
                if (pos >= w.start && pos < w.end) return true;
            }
            return false;
        }

        double Scanner::timeAt(int64_t pos) const {
            if (points.empty()) return NAN;
            if (pos <= points.front().first) return points.front().second;
            if (pos >= points.back().first) return points.back().second;
            auto hi = std::upper_bound(points.begin(), points.end(), std::make_pair(pos, (double) INFINITY));
            auto lo = hi - 1;
            const double span = (double) std::max<int64_t>(1, hi->first - lo->first);
            return lo->second + (hi->second - lo->second) * (double) (pos - lo->first) / span;
        }

        void Scanner::judge() {
            std::sort(points.begin(), points.end());
            points.erase(std::unique(points.begin(), points.end()), points.end());
            const double duration = result.duration;
            for (auto &kv: tracks) {
                if (kv.second.type != TYPE_SUBTITLE) continue;
                Track &t = kv.second.sub;
                const Collected &c = collected[t.number];
                if (t.encrypted) {
                    t.where = Where::Unreadable;
                    t.note = "encrypted";
                    continue;
                }
                if (c.blocks.empty()) {
                    if (t.met > 0) {
                        t.where = Where::InPlace;   // met, only laced: mpv drops them (note says so)
                    } else if (!result.undeclared.empty()) {
                        t.where = Where::Undeclared;
                    } else if (t.cueEntries > 0) {
                        t.where = Where::NotMet;
                    } else if (result.cuesIndexSubtitles
                               || (duration > 0 && result.filmSecondsRead >= 0.25 * duration)) {
                        // the Cues index the other subtitle tracks and none of this one, or a quarter of the film
                        // was read: no text for it
                        t.where = Where::Empty;
                    } else {
                        t.where = Where::NotFound;
                    }
                    continue;
                }
                std::vector<double> offsets, filmTimes;
                for (const auto &b: c.blocks) {
                    const double ft = timeAt(b.second.pos);
                    if (std::isfinite(ft)) {
                        offsets.push_back(b.second.time - ft);
                        filmTimes.push_back(ft);
                    }
                }
                if (offsets.empty()) {
                    t.where = Where::InPlace;   // nothing to compare with (no video): taken as read in order
                    continue;
                }
                std::sort(offsets.begin(), offsets.end());
                const double med = offsets[offsets.size() / 2];
                const auto mm = std::minmax_element(filmTimes.begin(), filmTimes.end());
                const double ref = duration > 0 ? duration : std::max(1.0, points.back().second);
                t.offsetSeconds = med;
                // a block's place is uncertain by a cluster (a few seconds of film): within 10 s is in place
                size_t near = 0;
                for (double o: offsets) {
                    near += std::fabs(o) <= 10;
                }
                if ((double) near >= 0.9 * (double) offsets.size()) {
                    t.where = Where::InPlace;
                } else if (*mm.second - *mm.first <= 0.05 * ref) {
                    // all of it in one part of the file, away from its times: before or after the film
                    double mean = 0;
                    for (double f: filmTimes) mean += f;
                    mean /= (double) filmTimes.size();
                    t.where = mean < 0.5 * ref ? Where::AtStart : Where::AtEnd;
                } else {
                    t.where = Where::Elsewhere;
                }
            }
        }

        // reads the whole run of a moved track's blocks (at the start or the end of the file) as far as Limits allow
        void Scanner::collectRun(Track &t) {
            if (!t.text()) {
                t.note = "picture subtitles: not collected";
                return;
            }
            if (!t.note.empty() && t.note != "laced blocks (mpv drops them)") {
                return;   // not decodable
            }
            size_t budget = limits.collectBytes;
            const int number = t.number;
            if (t.where == Where::AtStart) {
                // from the first cluster on, until a few clusters / some megabytes in a row hold none of it
                int quiet = 0;   // clusters in a row without it, once it was met
                bool seen = false;
                const Window w = scanFrom(firstCluster, budget, [&](const std::set<int> &here) {
                    if (here.count(number)) {
                        seen = true;
                        quiet = 0;
                    } else if (seen) {
                        quiet++;
                    }
                    return !(seen && quiet >= 4);
                });
                t.complete = reader.ok() && ((seen && quiet >= 4) || w.reachedEnd);
                if (!t.complete) {
                    t.note = "its text runs beyond what was read";
                }
            } else if (t.where == Where::AtEnd) {
                // back from the end of the file until a window starts before the run, then forward to the end
                int64_t step = (int64_t) limits.windowBytes;
                int64_t from = -1;
                while ((size_t) step <= budget && reader.ok()) {
                    const int64_t at = findCluster(std::max(firstCluster, s1 - step), (int64_t) limits.windowBytes);
                    if (at < 0) break;
                    bool firstHasIt = false, any = false;
                    // look at the first cluster only: does the run begin before it?
                    Elem c;
                    if (element(reader, at, s1, c) && c.id == ID_CLUSTER) {
                        std::set<int> here;
                        scanCluster(c, at + (int64_t) limits.windowBytes, here);
                        firstHasIt = here.count(number) > 0;
                        any = true;
                    }
                    if (!any) break;
                    if (!firstHasIt || at <= firstCluster) {
                        from = at;
                        break;
                    }
                    step *= 2;
                }
                if (from < 0) {
                    t.note = "its text runs beyond what was read";
                    return;
                }
                Window w = scanFrom(from, (size_t) (s1 - from), nullptr);
                t.complete = w.reachedEnd && reader.ok();
                if (!t.complete) t.note = "its text runs beyond what was read";
            }
        }

        void Scanner::finish() {
            for (auto &kv: tracks) {
                if (kv.second.type != TYPE_SUBTITLE) continue;
                Track &t = kv.second.sub;
                const Collected &c = collected[t.number];
                if (t.complete && (t.where == Where::AtStart || t.where == Where::AtEnd)) {
                    for (const auto &b: c.blocks) {
                        if (b.second.payload.empty()) continue;
                        Line l;
                        l.start = b.second.time;
                        l.end = b.second.duration > 0 ? b.second.time + b.second.duration : -1;
                        l.text = b.second.payload;
                        if (t.codec == "S_TEXT/ASS" || t.codec == "S_TEXT/SSA") {
                            l.order = std::atoi(l.text.c_str());
                        }
                        t.lines.push_back(std::move(l));
                        if (t.lines.size() >= 200000) break;
                    }
                    std::stable_sort(t.lines.begin(), t.lines.end(), [](const Line &a, const Line &b) {
                        return a.start != b.start ? a.start < b.start : a.order < b.order;
                    });
                    if (t.cueEntries > 0 && t.lines.size() < t.cueEntries) {
                        t.complete = false;
                        t.note = "fewer lines than the Cues list";
                    }
                    if (t.lines.empty()) {
                        t.complete = false;
                        if (t.note.empty()) t.note = "no text in its blocks";
                    }
                }
                if (!t.complete) {
                    t.lines.clear();
                }
                result.tracks.push_back(t);
            }
            std::sort(result.tracks.begin(), result.tracks.end(),
                      [](const Track &a, const Track &b) { return a.order < b.order; });
        }

        Result Scanner::run() {
            result.fileSize = -1;
            if (!head()) {
                result.fileSize = reader.size();
                return result;
            }
            result.fileSize = reader.size();
            bool anySub = false;
            for (const auto &t: tracks) anySub |= t.second.type == TYPE_SUBTITLE;
            if (!anySub || firstCluster < 0) {
                for (auto &kv: tracks) {
                    if (kv.second.type == TYPE_SUBTITLE) result.tracks.push_back(kv.second.sub);
                }
                return result;
            }
            const size_t wb = limits.windowBytes;
            scanFrom(firstCluster, wb, nullptr);
            if (reader.ok() && s1 - firstCluster > (int64_t) wb) {
                const int64_t tail = findCluster(std::max(firstCluster, s1 - (int64_t) wb), (int64_t) wb);
                if (tail >= 0 && !covered(tail)) scanFrom(tail, wb, nullptr);
            }
            // places spread over the file: the subtitle tracks' own Cues entries when there are any
            std::vector<int64_t> places;
            std::vector<std::pair<int64_t, double>> allSubCues;
            for (const auto &kv: subCues) allSubCues.insert(allSubCues.end(), kv.second.begin(), kv.second.end());
            std::sort(allSubCues.begin(), allSubCues.end());
            for (int i = 1; i <= limits.windows; i++) {
                if (!allSubCues.empty()) {
                    places.push_back(allSubCues[(allSubCues.size() - 1) * (size_t) i / (size_t) (limits.windows + 1)].first);
                } else {
                    places.push_back(firstCluster + (s1 - firstCluster) / (limits.windows + 1) * i);
                }
            }
            for (const auto &kv: tracks) {
                result.cuesIndexSubtitles |= kv.second.type == TYPE_SUBTITLE && kv.second.sub.cueEntries > 0;
            }
            for (int64_t p: places) {
                if (!reader.ok()) break;
                const int64_t at = findCluster(p, (int64_t) wb);
                if (at >= 0 && !covered(at)) scanFrom(at, wb, nullptr);
            }
            // a track met nowhere in a file whose Cues do not say where subtitles are: more places, in between the
            // ones read (halving the steps), as far as sampleBytes go
            auto unmet = [&] {
                for (const auto &kv: tracks) {
                    if (kv.second.type == TYPE_SUBTITLE && collected[kv.first].blocks.empty() && kv.second.sub.met == 0)
                        return true;
                }
                return false;
            };
            const uint64_t sampleStart = result.bytesRead;
            for (int parts = 2 * (limits.windows + 1); !result.cuesIndexSubtitles && result.undeclared.empty()
                                                        && unmet() && reader.ok()
                                                        && result.bytesRead - sampleStart < limits.sampleBytes;
                 parts *= 2) {
                for (int i = 1; i < parts && reader.ok() && result.bytesRead - sampleStart < limits.sampleBytes
                                && unmet() && result.undeclared.empty(); i += 2) {
                    const int64_t at = findCluster(firstCluster + (s1 - firstCluster) / parts * i, (int64_t) wb);
                    if (at >= 0 && !covered(at)) scanFrom(at, wb, nullptr);
                }
                if (parts > 4096) break;
            }
            if (!reader.ok()) {
                result.truncated = true;
            }
            judge();
            for (auto &kv: tracks) {
                if (kv.second.type != TYPE_SUBTITLE || !reader.ok()) continue;
                Track &t = kv.second.sub;
                if (t.where == Where::AtStart || t.where == Where::AtEnd) {
                    collectRun(t);
                }
            }
            finish();
            return result;
        }

        std::string clock(double s, bool ass) {
            if (s < 0) s = 0;
            long long ms = (long long) std::llround(s * 1000);
            const long long h = ms / 3600000;
            ms %= 3600000;
            const long long m = ms / 60000;
            ms %= 60000;
            const long long sec = ms / 1000;
            ms %= 1000;
            char buf[40];
            if (ass) {
                std::snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld.%02lld", h, m, sec, ms / 10);
            } else {
                std::snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld,%03lld", h, m, sec, ms);
            }
            return buf;
        }

        std::string withoutCr(const std::string &s) {
            std::string out;
            out.reserve(s.size());
            for (size_t i = 0; i < s.size(); i++) {
                if (s[i] == '\r') {
                    if (i + 1 < s.size() && s[i + 1] == '\n') continue;
                    out += '\n';
                } else if (s[i] != '\0') {
                    out += s[i];
                }
            }
            while (!out.empty() && out.back() == '\n') out.pop_back();
            return out;
        }

        // the ends of lines without a duration: their reading time, never past the next line's start
        std::vector<double> ends(const std::vector<Line> &lines, bool ass) {
            std::vector<double> e(lines.size());
            for (size_t i = 0; i < lines.size(); i++) {
                const Line &l = lines[i];
                if (l.end > l.start) {
                    e[i] = l.end;
                    continue;
                }
                std::string text = l.text;
                if (ass) {   // the text is the 9th field
                    size_t p = 0;
                    for (int f = 0; f < 8 && p != std::string::npos; f++) {
                        p = text.find(',', p);
                        if (p != std::string::npos) p++;
                    }
                    if (p != std::string::npos) text = text.substr(p);
                }
                double end = l.start + readingSeconds(text);
                for (size_t j = i + 1; j < lines.size(); j++) {
                    if (lines[j].start > l.start) {
                        end = std::min(end, lines[j].start);
                        break;
                    }
                }
                e[i] = std::max(end, l.start + 0.3);
            }
            return e;
        }
    }

    const char *whereName(Where w) {
        switch (w) {
            case Where::InPlace: return "IN PLACE";
            case Where::AtStart: return "AT THE START";
            case Where::AtEnd: return "AT THE END";
            case Where::Elsewhere: return "AWAY FROM ITS TIME";
            case Where::Empty: return "EMPTY";
            case Where::Undeclared: return "UNDECLARED";
            case Where::NotMet: return "NOT MET";
            case Where::Unreadable: return "UNREADABLE";
            case Where::NotFound: return "NOT FOUND";
        }
        return "?";
    }

    bool Track::text() const {
        return codec == "S_TEXT/UTF8" || codec == "S_TEXT/ASS" || codec == "S_TEXT/SSA" || codec == "S_TEXT/ASCII";
    }

    const Track *Result::track(int number) const {
        for (const auto &t: tracks) {
            if (t.number == number) return &t;
        }
        return nullptr;
    }

    std::string Result::summary() const {
        char buf[512];
        std::string out;
        if (!matroska) {
            std::snprintf(buf, sizeof(buf), "not checked: %s; read %.1f MB in %d request(s)",
                          error.empty() ? "not Matroska" : error.c_str(), (double) bytesRead / 1048576.0, reads);
            return buf;
        }
        std::snprintf(buf, sizeof(buf), "Matroska %.0f MB, %.0f s, %llu cue points%s%s; ",
                      fileSize > 0 ? (double) fileSize / 1048576.0 : -1.0, duration, (unsigned long long) cuePoints,
                      muxingApp.empty() ? "" : ", muxed by ", muxingApp.substr(0, 40).c_str());
        out += buf;
        if (tracks.empty()) {
            out += "no subtitle track";
        }
        for (size_t i = 0; i < tracks.size(); i++) {
            const Track &t = tracks[i];
            std::snprintf(buf, sizeof(buf), "%strack %d (%s %s): %s, %llu block(s) met, %llu in the Cues",
                          i ? "; " : "", t.number, t.codec.c_str(), t.lang.c_str(), whereName(t.where),
                          (unsigned long long) t.met, (unsigned long long) t.cueEntries);
            out += buf;
            if (t.where == Where::Elsewhere || t.where == Where::AtStart || t.where == Where::AtEnd) {
                std::snprintf(buf, sizeof(buf), " (%+.0f s from the film's time there)", t.offsetSeconds);
                out += buf;
            }
            if (t.complete) {
                std::snprintf(buf, sizeof(buf), ", %zu line(s) collected", t.lines.size());
                out += buf;
            }
            if (!t.note.empty()) {
                out += ", " + t.note;
            }
        }
        if (!undeclared.empty()) {
            out += "; blocks with undeclared track numbers:";
            for (const auto &u: undeclared) {
                std::snprintf(buf, sizeof(buf), " %d x%llu", u.first, (unsigned long long) u.second);
                out += buf;
            }
        }
        if (malformed) {
            std::snprintf(buf, sizeof(buf), "; %llu malformed block(s)", (unsigned long long) malformed);
            out += buf;
        }
        std::snprintf(buf, sizeof(buf), "; Cues %s subtitles; %.0f s of the film read", cuesIndexSubtitles ? "index"
                      : "do not index", filmSecondsRead);
        out += buf;
        std::snprintf(buf, sizeof(buf), "; read %.1f MB in %d request(s)%s%s%s", (double) bytesRead / 1048576.0, reads,
                      truncated ? ", limits reached" : "", error.empty() ? "" : ", ", error.c_str());
        out += buf;
        return out;
    }

    double readingSeconds(const std::string &text) {
        size_t chars = 0;
        for (unsigned char c: text) {
            chars += (c & 0xC0) != 0x80;
        }
        return std::min(7.0, std::max(1.5, 1.0 + (double) chars / 17.0));
    }

    Result scan(Source &source, const Limits &limits, const std::function<bool()> &canceled) {
        Scanner s(source, limits, canceled);
        return s.run();
    }

    std::string subtitleFile(const Track &track, std::string &extension) {
        extension.clear();
        if (!track.complete || track.lines.empty() || !track.text()) {
            return "";
        }
        const bool ass = track.codec == "S_TEXT/ASS" || track.codec == "S_TEXT/SSA";
        const std::vector<double> end = ends(track.lines, ass);
        std::string out;
        if (!ass) {
            extension = "srt";
            int n = 0;
            for (size_t i = 0; i < track.lines.size(); i++) {
                const std::string text = withoutCr(track.lines[i].text);
                if (text.empty()) continue;
                out += std::to_string(++n) + "\n" + clock(track.lines[i].start, false) + " --> "
                       + clock(end[i], false) + "\n" + text + "\n\n";
            }
            return n ? out : "";
        }
        extension = "ass";
        std::string header = withoutCr(track.codecPrivate);
        if (header.find("[Script Info]") == std::string::npos) {
            header = "[Script Info]\nScriptType: v4.00+\n" + header;
        }
        if (header.find("[Events]") == std::string::npos) {
            header += "\n\n[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text";
        }
        out = header + "\n";
        int n = 0;
        for (size_t i = 0; i < track.lines.size(); i++) {
            // ReadOrder, Layer, Style, Name, MarginL, MarginR, MarginV, Effect, Text
            const std::string &p = track.lines[i].text;
            const size_t first = p.find(',');
            if (first == std::string::npos) continue;
            const std::string rest = withoutCr(p.substr(first + 1));   // Layer ... Text
            const size_t layerEnd = rest.find(',');
            if (layerEnd == std::string::npos) continue;
            std::string layer = rest.substr(0, layerEnd);
            if (track.codec == "S_TEXT/SSA") layer = "0";   // SSA's "Marked" field
            std::string text = rest.substr(layerEnd + 1);
            for (char &c: text) {
                if (c == '\n') c = ' ';
            }
            out += "Dialogue: " + layer + "," + clock(track.lines[i].start, true) + "," + clock(end[i], true) + ","
                   + text + "\n";
            n++;
        }
        return n ? out : "";
    }
}
