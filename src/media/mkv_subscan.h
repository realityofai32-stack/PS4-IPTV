// NG25: where a Matroska film keeps its subtitle text, and the text itself when a player reading the film in order
// cannot reach it (host-testable: the file is read through Source, an HTTP Range request per read in the app).
//
// Why: mpv reads a Matroska film in order from where playback starts. A subtitle track whose blocks are stored at
// the start of the file (before the film), at its end, under a track number the Tracks element does not declare, or
// not at all gives no line after a resume: the console log then says "V7: subtitle stream N: 0 packets from the
// file" (NG23 / NG24, John Wick 3). tests/v7-ng24/mkv_layouts.py makes each layout; tests/v7-ng24/mkv_subprobe.py
// is the PC tool this ports.
//
// What scan() reads (each a bounded range): the head (EBML header, SeekHead, Info, Tracks), the Cues, a window at the
// first cluster, one at the end and a few spread over the file (at the subtitle tracks' own Cues entries when the
// Cues list them). A track whose text is all stored at the start or the end is then read completely, as far as
// Limits allow: those are the tracks a player can be given as a file (subtitleFile()).
//
// Never read or written: the address (Source has it), the text in any log line (summary() has none).

#ifndef PS4IPTV_MEDIA_MKV_SUBSCAN_H
#define PS4IPTV_MEDIA_MKV_SUBSCAN_H

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace mkvscan {

    // a file read in byte ranges
    class Source {
    public:
        virtual ~Source() = default;

        // the bytes [pos, pos + len), fewer only at the end of the file. false with a short error naming no address.
        virtual bool read(int64_t pos, size_t len, std::string &out, std::string &error) = 0;

        // the file's size in bytes, -1 when not known (the first read may tell it)
        virtual int64_t size() = 0;
    };

    struct Limits {
        size_t headBytes = 512 * 1024;            // the first read: EBML header, SeekHead, Info, Tracks
        size_t cuesBytes = 8u * 1024 * 1024;      // most read for the Cues
        size_t windowBytes = 2u * 1024 * 1024;    // read at each place
        int windows = 6;                          // places spread over the file (besides its start and end)
        // more places, while a track was met nowhere and the Cues do not index subtitles (most read in all)
        size_t sampleBytes = 24u * 1024 * 1024;
        size_t collectBytes = 48u * 1024 * 1024;  // most read to collect a moved track's text completely
        int maxReads = 48;                        // Source::read calls in all
        size_t maxTextBytes = 4u * 1024 * 1024;   // text kept per track
    };

    enum class Where {
        InPlace,      // met where its time is in the file: a player reading in order gets it
        AtStart,      // all of it before the film: read only when a film plays from its very start
        AtEnd,        // all of it after the film
        Elsewhere,    // ahead of or behind its time (by a constant amount, or scattered)
        Empty,        // declared, but no block in any place read and none in the Cues: the file has no text for it
        Undeclared,   // no block with its number, but blocks with numbers the Tracks element does not declare
        NotMet,       // the Cues list it, but no block was in the places read
        Unreadable,   // encrypted, or compressed in a way this build cannot read
        NotFound      // no block in the places read, which are too little of a film whose Cues do not index
                      // subtitles to call it empty
    };

    const char *whereName(Where w);   // "IN PLACE", "AT THE START" ... (log text)

    struct Line {
        double start = 0;      // seconds
        double end = -1;       // seconds; < 0: the block gave no duration
        int order = 0;         // ASS / SSA ReadOrder
        std::string text;      // the block's payload (decoded)
    };

    struct Track {
        int number = 0;        // Matroska TrackNumber (mpv's "src-id" for a Matroska file)
        int order = 0;         // its place among the file's subtitle tracks, 0 = first
        std::string codec;     // CodecID: "S_TEXT/UTF8", "S_TEXT/ASS" ...
        std::string lang;      // Language ("und" when not set), LanguageIETF when set
        std::string name;
        std::string codecPrivate;   // ASS / SSA header
        Where where = Where::Empty;
        uint64_t met = 0;           // blocks met in the places read
        uint64_t cueEntries = 0;    // CueTrackPositions for this track
        bool encrypted = false;
        int compression = -1;       // ContentCompAlgo, -1 none
        std::string compSettings;   // header-stripping bytes (algo 3)
        double offsetSeconds = 0;   // Elsewhere: median (block time - film time at its place)
        std::vector<Line> lines;    // collected text (AtStart / AtEnd), in time order
        bool complete = false;      // every block of it collected: usable as a file
        std::string note;           // why not complete / why not usable (log text)

        bool text() const;          // S_TEXT/UTF8, S_TEXT/ASS, S_TEXT/SSA (what subtitleFile() writes)
    };

    struct Result {
        bool matroska = false;
        std::string error;          // reading failed / not Matroska (log text, no address)
        int64_t fileSize = -1;
        double duration = 0;        // seconds (Info), 0 when not given
        std::string muxingApp, writingApp;
        uint64_t cuePoints = 0;
        bool cuesIndexSubtitles = false;   // some subtitle track has Cues entries (mkvmerge, FFmpeg write them)
        double filmSecondsRead = 0;        // film time in the places read (from their clusters' times)
        std::vector<Track> tracks;  // the subtitle tracks, in the file's order
        std::map<int, uint64_t> undeclared;   // blocks met per track number the Tracks element does not declare
        uint64_t malformed = 0;     // blocks whose header or lacing does not fit
        uint64_t bytesRead = 0;
        int reads = 0;
        bool truncated = false;     // Limits ended a part of the scan early

        const Track *track(int number) const;

        // one log line: sizes, tracks, verdicts, what was read (no address, no text)
        std::string summary() const;
    };

    // canceled: asked between reads (a stream of the same server opens: the scan stops at once)
    Result scan(Source &source, const Limits &limits, const std::function<bool()> &canceled);

    // a track's collected text as a file a player reads: SubRip for S_TEXT/UTF8, ASS for S_TEXT/ASS and S_TEXT/SSA.
    // "" when the track is not complete or not text. extension: "srt" / "ass".
    std::string subtitleFile(const Track &track, std::string &extension);

    // reading time of a line without a duration (seconds): as mpv's sd_ass patch shows such lines (NG22)
    double readingSeconds(const std::string &text);
}

#endif // PS4IPTV_MEDIA_MKV_SUBSCAN_H
