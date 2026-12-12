// NG25: embedded subtitles that never reach the screen (the JW3 case, docs/ng25/SUBTITLES.md).
//
// While a film plays, Playback counts per embedded text subtitle track how long it was on (playing, shown) and how
// long a line of it was on screen. A Matroska film whose shown track put no line on screen for MIN_SHOWN_SECONDS is
// checked after it stopped - never while a stream plays (V7 reads one stream at a time): media/mkv_subscan.h reads the
// file's head, Cues and a few places, and says where each text track's blocks are. The verdict is kept per item
// (`<data>/cache/subtitle-check/<key>.json`); a track whose text was stored before or after the film is collected
// whole and kept beside it as an SRT / ASS file. The next time the item plays:
//   - a rescued track is added as an external track ("Turkish · recovered") and chosen like any other;
//   - an embedded track that shows nothing (stored where mpv never reads it, missing, under another track number) is
//     never chosen automatically, and the menu says why;
//   - when the language wanted has no working track, the viewer is told once (and that a subtitle file can be loaded
//     from a USB drive).
// Host-testable: the scan reads a Source; files go through platform/fs.

#ifndef PS4IPTV_PLAYER_SUBTITLE_CHECK_H
#define PS4IPTV_PLAYER_SUBTITLE_CHECK_H

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../media/mkv_subscan.h"

namespace subcheck {

    constexpr const char *DIR = "cache/subtitle-check";   // below the app's data folder
    constexpr size_t MAX_RECORDS = 48;                      // the oldest records (and their files) go first
    // seconds of playing with an embedded text track on, without one line of it on screen, that make a film worth
    // checking (films start quietly; one minute without a line in a film whose track is on is rare, and a check that
    // finds the text in place costs a few MB read once)
    constexpr double MIN_SHOWN_SECONDS = 60;
    // a check that failed (network, refused) is tried again after this long
    constexpr int64_t RETRY_FAILED_SECONDS = 24 * 3600;

    // one embedded text subtitle track, as Playback saw it in a session
    struct Watch {
        int srcId = 0;            // mpv's src-id: the Matroska TrackNumber
        std::string lang;
        std::string codec;
        double shownSeconds = 0;  // playing with the track on (selected, not hidden)
        double textSeconds = 0;   // ... with one of its lines on screen
    };

    // a Matroska file (mpv's file-format "mkv" / "matroska" / "webm"), not HLS, and a track on for long without text
    bool worthChecking(const std::vector<Watch> &watched, const std::string &fileFormat);

    struct TrackRecord {
        int number = 0;           // TrackNumber (= mpv's src-id)
        std::string lang;
        std::string name;
        std::string codec;
        std::string where;        // mkvscan::whereName (stable words: "IN PLACE", "AT THE END" ...)
        std::string file;         // the rescued text's file name in DIR ("" = none)
        size_t lines = 0;
    };

    struct Record {
        int64_t checkedAt = 0;    // unix seconds
        bool matroska = false;
        std::string error;        // the scan failed ("" = it ran): tried again after RETRY_FAILED_SECONDS
        bool truncated = false;
        std::string summary;      // the scan's log line (no address, no text)
        std::vector<TrackRecord> tracks;
    };

    // the record's name for an item: 16 hex digits from what identifies it (a profile and item id, a local path).
    // Neither an address nor a path is written anywhere.
    std::string key(const std::string &identity);

    std::string toJson(const Record &r);

    bool fromJson(const std::string &text, Record &out);

    // a track the player shows nothing (or nothing at the right time) from: every verdict but "IN PLACE" and the
    // undecided ones ("NOT FOUND", "NOT MET", unreadable)
    bool broken(const std::string &where);

    // the record of a track (by TrackNumber), nullptr when none
    const TrackRecord *find(const Record &r, int number);

    // runs the scan and keeps what it found in `dir` (which must exist): `<key>.json` and `<key>-<n>.srt|ass` for each
    // rescued track. The record is returned; nothing is written when the scan was stopped (`canceled`).
    Record check(mkvscan::Source &source, const mkvscan::Limits &limits, const std::function<bool()> &canceled,
                 const std::string &dir, const std::string &key, int64_t now, bool &stopped);

    // the item's record: false when there is none (or it cannot be read)
    bool load(const std::string &dir, const std::string &key, Record &out);

    // a check is due: no record, or a failed one older than RETRY_FAILED_SECONDS
    bool due(const std::string &dir, const std::string &key, int64_t now);

    // keeps at most maxRecords records, the oldest removed first with their files; only names this module makes are
    // touched
    void trim(const std::string &dir, size_t maxRecords);
}

#endif // PS4IPTV_PLAYER_SUBTITLE_CHECK_H
