#include "stream_plan.h"

#include <algorithm>
#include <map>
#include <vector>

namespace torrent {

    int pieceAt(const Layout &l, int64_t pos) {
        if (!l.valid()) {
            return 0;
        }
        pos = std::max<int64_t>(0, std::min(pos, l.fileSize - 1));
        int64_t p = (l.fileOffset + pos) / l.pieceLength;
        return (int) std::min<int64_t>(p, l.numPieces - 1);
    }

    int firstPiece(const Layout &l) { return pieceAt(l, 0); }

    int lastPiece(const Layout &l) { return pieceAt(l, l.fileSize - 1); }

    void bytesOf(const Layout &l, int p, int64_t &begin, int64_t &end) {
        begin = std::max<int64_t>(0, (int64_t) p * l.pieceLength - l.fileOffset);
        end = std::min<int64_t>(l.fileSize, ((int64_t) p + 1) * l.pieceLength - l.fileOffset);
        if (end < begin) {
            end = begin;
        }
    }

    std::vector<Deadline> plan(const Layout &l, const std::vector<int64_t> &positions, double bytesPerSecond,
                               const std::function<bool(int)> &have, const PlanSettings &s, bool withEnds) {
        std::vector<Deadline> out;
        if (!l.valid()) {
            return out;
        }
        double rate = bytesPerSecond > 0 ? bytesPerSecond : s.fallbackBytesPerSecond;
        std::map<int, int> earliest;   // piece -> ms
        auto want = [&earliest, &have](int p, int ms) {
            if (have && have(p)) {
                return;
            }
            auto it = earliest.find(p);
            if (it == earliest.end() || ms < it->second) {
                earliest[p] = ms;
            }
        };
        int first = firstPiece(l);
        int last = lastPiece(l);
        for (int64_t pos: positions) {
            pos = std::max<int64_t>(0, std::min(pos, l.fileSize - 1));
            int64_t ahead = (int64_t) (rate * s.aheadSeconds);
            ahead = std::max(s.minAheadBytes, std::min(ahead, s.maxAheadBytes));
            int from = pieceAt(l, pos);
            int to = std::min(last, pieceAt(l, std::min(l.fileSize - 1, pos + ahead)) + std::max(0, s.extraPieces));
            int urgent = 0;
            for (int p = from; p <= to; p++) {
                int64_t begin, end;
                bytesOf(l, p, begin, end);
                int ms;
                if (urgent < s.urgentPieces) {
                    ms = 0;
                    if (!(have && have(p))) {
                        urgent++;
                    }
                } else {
                    double seconds = (double) std::max<int64_t>(0, begin - pos) / rate;
                    ms = (int) std::min(600000.0, seconds * 500.0);   // half the time playback needs to get there
                }
                want(p, ms);
            }
        }
        if (withEnds) {
            int headEnd = pieceAt(l, std::min(l.fileSize - 1, s.headerBytes - 1));
            for (int p = first; p <= headEnd; p++) {
                want(p, 0);
            }
            int tailStart = pieceAt(l, std::max<int64_t>(0, l.fileSize - s.tailBytes));
            for (int p = tailStart; p <= last; p++) {
                want(p, 250);   // right after the start: the player reads it during its first second
            }
        }
        out.reserve(earliest.size());
        for (const auto &e: earliest) {
            out.push_back({e.first, e.second});
        }
        std::stable_sort(out.begin(), out.end(), [](const Deadline &a, const Deadline &b) {
            return a.ms != b.ms ? a.ms < b.ms : a.piece < b.piece;
        });
        if (out.size() > (size_t) MAX_DEADLINES) {
            out.resize((size_t) MAX_DEADLINES);
        }
        return out;
    }

    int64_t contiguousFrom(const Layout &l, int64_t pos, const std::function<bool(int)> &have) {
        if (!l.valid() || pos >= l.fileSize) {
            return 0;
        }
        pos = std::max<int64_t>(0, pos);
        int p = pieceAt(l, pos);
        int last = lastPiece(l);
        int64_t end = pos;
        while (p <= last && have(p)) {
            int64_t b, e;
            bytesOf(l, p, b, e);
            end = e;
            p++;
        }
        return std::max<int64_t>(0, end - pos);
    }

    int64_t readyBytes(const Layout &l, int64_t pos, double bytesPerSecond) {
        double rate = bytesPerSecond > 0 ? bytesPerSecond : 1.25e6;
        int64_t want = (int64_t) (rate * 4);
        want = std::max<int64_t>(1ll << 20, std::min<int64_t>(want, 24ll << 20));
        return std::max<int64_t>(0, std::min(want, l.fileSize - std::max<int64_t>(0, pos)));
    }

    int64_t readyMissing(const Layout &l, int64_t pos, double bytesPerSecond, int64_t tailBytes, bool tailDone,
                         const std::function<bool(int)> &have) {
        if (l.numPieces <= 0 || l.pieceLength <= 0 || l.fileSize <= 0) {
            return 0;
        }
        pos = std::max<int64_t>(0, std::min(pos, l.fileSize - 1));
        std::vector<int> pieces;
        const int64_t need = readyBytes(l, pos, bytesPerSecond);
        if (need > 0) {
            for (int p = pieceAt(l, pos); p <= pieceAt(l, pos + need - 1); p++) {
                pieces.push_back(p);
            }
        }
        if (!tailDone) {
            for (int p = pieceAt(l, std::max<int64_t>(0, l.fileSize - tailBytes)); p <= lastPiece(l); p++) {
                pieces.push_back(p);
            }
        }
        std::sort(pieces.begin(), pieces.end());
        pieces.erase(std::unique(pieces.begin(), pieces.end()), pieces.end());
        int64_t missing = 0;
        for (int p: pieces) {
            if (!have(p)) {
                missing += l.pieceLength;
            }
        }
        return missing;
    }

    double readiness(const Layout &l, int64_t pos, double bytesPerSecond, const std::function<bool(int)> &have) {
        int64_t need = readyBytes(l, pos, bytesPerSecond);
        if (need <= 0) {
            return 1;
        }
        return std::min(1.0, (double) contiguousFrom(l, pos, have) / (double) need);
    }
}
