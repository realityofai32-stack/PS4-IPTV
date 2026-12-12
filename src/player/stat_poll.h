// mpv's playback statistics, read without ever waiting for mpv.
//
// mpv_get_property() waits until mpv's core thread is free. That thread also runs the video filters, so reading 13
// values on the drawing thread stopped it for up to 27 ms (measured with mpv 0.34.1 on a PC, tests/v7-ng3), long
// enough to lose pictures of a 50 fps video - which V7 then took for a slow filter. Here the questions are only
// queued; the answers come as events.
//
//   request()   asks for everything, unless the last answers are still on their way (3 s at most)
//   reply()     takes an MPV_EVENT_GET_PROPERTY_REPLY; true when the last answer of a batch arrived
//   reset()     a new file: answers still on their way belong to the old one and are ignored

#ifndef PS4IPTV_PLAYER_STAT_POLL_H
#define PS4IPTV_PLAYER_STAT_POLL_H

#include <cstdint>
#include <optional>
#include <string>

struct mpv_handle;
struct mpv_event;

struct StatValues {   // empty: mpv has no value now
    std::optional<std::string> hwdec, audioOutput, subText;
    std::optional<bool> interlaced;   // video-frame-info/interlaced: the picture on screen (after the filters)
    std::optional<int64_t> outputRate, outputChannels, droppedFrames, decoderDrops, cacheSpeed;
    std::optional<double> timePos, cacheSeconds, videoBitrate, filterFps, avSync, audioPts;
};

class StatPoll {
public:
    static constexpr double GIVE_UP_SECONDS = 3;

    // false: not sent (the last batch is still open, or mpv refused a question)
    bool request(mpv_handle *h, bool subtitles, double now);

    bool reply(const mpv_event *e);

    void reset();

    const StatValues &values() const { return current; }

    unsigned long givenUp() const { return lost; }

private:
    StatValues incoming, current;
    uint64_t batch = 0;
    int open = 0;             // answers still missing
    double sentAt = 0;
    unsigned long lost = 0;   // batches without all their answers
};

#endif // PS4IPTV_PLAYER_STAT_POLL_H
