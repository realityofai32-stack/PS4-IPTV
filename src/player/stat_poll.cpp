#include "stat_poll.h"

#include <cmath>

// only functions that never wait: nothing here goes through the client service of the hardware decoder builds
#include <mpv/client.h>

namespace {

    // the low byte of a question's number; the rest is its batch
    enum Id : uint64_t {
        Hwdec, AudioOutput, SubText, OutputRate, OutputChannels, DroppedFrames, DecoderDrops, CacheSpeed,
        TimePos, CacheSeconds, VideoBitrate, FilterFps, AvSync, AudioPts, Interlaced
    };

    struct Question {
        Id id;
        const char *name;
        mpv_format format;
    };

    constexpr Question QUESTIONS[] = {
            {Hwdec, "hwdec-current", MPV_FORMAT_STRING},
            {AudioOutput, "current-ao", MPV_FORMAT_STRING},
            {OutputRate, "audio-out-params/samplerate", MPV_FORMAT_INT64},
            {OutputChannels, "audio-out-params/channel-count", MPV_FORMAT_INT64},
            {TimePos, "time-pos", MPV_FORMAT_DOUBLE},
            {CacheSeconds, "demuxer-cache-duration", MPV_FORMAT_DOUBLE},
            {DroppedFrames, "frame-drop-count", MPV_FORMAT_INT64},
            {DecoderDrops, "decoder-frame-drop-count", MPV_FORMAT_INT64},
            {VideoBitrate, "video-bitrate", MPV_FORMAT_DOUBLE},
            {CacheSpeed, "cache-speed", MPV_FORMAT_INT64},
            {FilterFps, "estimated-vf-fps", MPV_FORMAT_DOUBLE},
            {AvSync, "avsync", MPV_FORMAT_DOUBLE},
            {AudioPts, "audio-pts", MPV_FORMAT_DOUBLE},
            {Interlaced, "video-frame-info/interlaced", MPV_FORMAT_FLAG},
            {SubText, "sub-text", MPV_FORMAT_STRING}};   // last: only with a subtitle track
}

bool StatPoll::request(mpv_handle *h, bool subtitles, double now) {
    if (open > 0) {
        if (now - sentAt < GIVE_UP_SECONDS) {
            return false;
        }
        lost++;   // late answers carry the old batch number
    }
    batch++;
    open = 0;
    sentAt = now;
    incoming = StatValues();
    for (const Question &q: QUESTIONS) {
        if (q.id == SubText && !subtitles) {
            continue;
        }
        if (mpv_get_property_async(h, batch << 8 | q.id, q.name, q.format) >= 0) {
            open++;
        }
    }
    return open > 0;
}

bool StatPoll::reply(const mpv_event *e) {
    if (e == nullptr || e->event_id != MPV_EVENT_GET_PROPERTY_REPLY || e->reply_userdata >> 8 != batch || open <= 0) {
        return false;
    }
    auto *p = static_cast<const mpv_event_property *>(e->data);
    if (e->error >= 0 && p != nullptr && p->data != nullptr) {
        auto text = [p](std::optional<std::string> &out) {
            if (p->format == MPV_FORMAT_STRING) {
                const char *s = *static_cast<char *const *>(p->data);
                out = s != nullptr ? s : "";
            }
        };
        auto whole = [p](std::optional<int64_t> &out) {
            if (p->format == MPV_FORMAT_INT64) {
                out = *static_cast<const int64_t *>(p->data);
            }
        };
        auto real = [p](std::optional<double> &out) {
            if (p->format == MPV_FORMAT_DOUBLE && std::isfinite(*static_cast<const double *>(p->data))) {
                out = *static_cast<const double *>(p->data);
            }
        };
        auto flag = [p](std::optional<bool> &out) {
            if (p->format == MPV_FORMAT_FLAG) {
                out = *static_cast<const int *>(p->data) != 0;
            }
        };
        switch (e->reply_userdata & 0xff) {
            case Hwdec: text(incoming.hwdec); break;
            case AudioOutput: text(incoming.audioOutput); break;
            case SubText: text(incoming.subText); break;
            case OutputRate: whole(incoming.outputRate); break;
            case OutputChannels: whole(incoming.outputChannels); break;
            case DroppedFrames: whole(incoming.droppedFrames); break;
            case DecoderDrops: whole(incoming.decoderDrops); break;
            case CacheSpeed: whole(incoming.cacheSpeed); break;
            case TimePos: real(incoming.timePos); break;
            case CacheSeconds: real(incoming.cacheSeconds); break;
            case VideoBitrate: real(incoming.videoBitrate); break;
            case FilterFps: real(incoming.filterFps); break;
            case AvSync: real(incoming.avSync); break;
            case AudioPts: real(incoming.audioPts); break;
            case Interlaced: flag(incoming.interlaced); break;
            default: break;
        }
    }
    if (--open > 0) {
        return false;
    }
    current = incoming;
    return true;
}

void StatPoll::reset() {
    batch++;
    open = 0;
    incoming = current = StatValues();
}
