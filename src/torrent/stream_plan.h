// Which pieces of a torrent's file are needed by when, while it plays (host-testable). The engine gives these to
// libtorrent as piece deadlines (torrent_handle::set_piece_deadline: its time-critical picker asks the fastest peers
// for them, in deadline order, and requests a late piece from a second peer) - not a strictly sequential download,
// which a single slow peer holding the next piece can stall (libtorrent.org/streaming.html).
//
//   window    from each position the player reads at: the pieces of the next aheadSeconds of the film (at least
//             minAheadBytes, at most maxAheadBytes and MAX_DEADLINES pieces). A piece's deadline is half the time
//             playback needs to reach it, so it arrives with margin; the first ones are urgent (0 ms).
//   ends      at the start the file's first headerBytes and last tailBytes too: players read a film's index there
//             (MP4 "moov" at the end of many files, Matroska cues / seek head)
//   rest      the other pieces of the file at a low priority (they fill in the background, so seeking back and the
//             next viewing are fast); every other file of the torrent is not downloaded (priority 0)
//
// A position is "ready" when the bytes from it on are there for readyBytes() (a few seconds of the film); the player
// starts once the start is ready (and, for a resume, the resume position).

#ifndef PS4IPTV_TORRENT_STREAM_PLAN_H
#define PS4IPTV_TORRENT_STREAM_PLAN_H

#include <cstdint>
#include <functional>
#include <vector>

namespace torrent {

    // where the file is in the torrent (libtorrent's file_storage: file_offset, file_size, piece_length)
    struct Layout {
        int64_t fileOffset = 0;     // the file's first byte, counted from the torrent's first byte
        int64_t fileSize = 0;
        int64_t pieceLength = 0;
        int numPieces = 0;          // of the whole torrent

        bool valid() const { return fileSize > 0 && pieceLength > 0 && numPieces > 0; }
    };

    // the piece holding the file's byte `pos` (clamped to the file)
    int pieceAt(const Layout &l, int64_t pos);

    int firstPiece(const Layout &l);

    int lastPiece(const Layout &l);

    // the file's bytes that piece `p` holds: [begin, end) in file positions (clamped to the file)
    void bytesOf(const Layout &l, int p, int64_t &begin, int64_t &end);

    struct PlanSettings {
        double aheadSeconds = 20;               // of the film, from the position read
        int64_t minAheadBytes = 8ll << 20;
        int64_t maxAheadBytes = 96ll << 20;
        int64_t headerBytes = 1ll << 20;        // the file's start, needed before anything plays
        int64_t tailBytes = 2ll << 20;          // its end (Matroska cues, an MP4 index; a larger index is read on
                                                // demand, those reads get deadlines like any other)
        double fallbackBytesPerSecond = 1.25e6; // 10 Mbit/s when the film's bitrate is not known
        int urgentPieces = 2;                   // the first pieces of a window: deadline 0 (ask now)
        int extraPieces = 0;                    // NG27-FIX1: pieces after the window's end (the engine's waiting
                                                // window: something still wanted when its part is there)
    };

    constexpr int MAX_DEADLINES = 32;           // pieces with a deadline at a time (libtorrent's picker cost; every
                                                // one of them is at top priority)

    struct Deadline {
        int piece;
        int ms;                                 // from now
    };

    // The deadlines for reads at `positions` (file positions, the most recent first), the pieces already there left
    // out. bytesPerSecond: the film's average bitrate (0 = not known: the fallback). withEnds: add the header and
    // tail. Pieces in order of deadline; each piece once (its earliest deadline).
    std::vector<Deadline> plan(const Layout &l, const std::vector<int64_t> &positions, double bytesPerSecond,
                               const std::function<bool(int)> &have, const PlanSettings &s, bool withEnds);

    // bytes available without a gap from file position `pos` on (to the file's end at most)
    int64_t contiguousFrom(const Layout &l, int64_t pos, const std::function<bool(int)> &have);

    // how much has to be there from a position before playback starts / resumes: 4 seconds of the film (1 MiB at
    // least, 24 MiB at most), never more than the rest of the file
    int64_t readyBytes(const Layout &l, int64_t pos, double bytesPerSecond);

    // the part of `readyBytes` that is there, 0..1 (what the "buffering" bar shows)
    double readiness(const Layout &l, int64_t pos, double bytesPerSecond, const std::function<bool(int)> &have);

    // NG28: the bytes still to download before Ready, in whole pieces (a piece is fetched and checked whole): the
    // missing pieces under readyBytes from `pos` and, unless `tailDone`, those of the file's last `tailBytes`, each
    // piece once. With 16 MiB pieces from one slow peer this is what makes a start take minutes (console, NG27-FIX1)
    int64_t readyMissing(const Layout &l, int64_t pos, double bytesPerSecond, int64_t tailBytes, bool tailDone,
                         const std::function<bool(int)> &have);
}

#endif // PS4IPTV_TORRENT_STREAM_PLAN_H
