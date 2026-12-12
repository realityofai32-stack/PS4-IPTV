// A network request that failed while a stream is open, as FFmpeg's log reports it. That alone says nothing about the
// stream: FFmpeg reconnects by itself (the stability presets ask for it), its HLS reader leaves out a missing piece and
// goes on with the next one, and what is already buffered keeps playing. It becomes the reason why playback stops when
//   - mpv ends the file while the failure is still open (nothing arrived after it), or
//   - nothing arrives and playback has run out of data, or
//   - nothing has been shown yet and nothing arrives for a while: a dead stream is given up quickly.
// Data that arrives after it (the end of the buffer moves on) closes the failure.
//
// No mpv and no time source in here: the host tests drive it.

#ifndef PS4IPTV_PLAYER_REQUEST_FAILURE_H
#define PS4IPTV_PLAYER_REQUEST_FAILURE_H

#include <algorithm>
#include <string>

namespace requestfailure {

    struct Failure {
        int kind = 0;                 // Playback's PlaybackError
        std::string message, detail;  // for the screen, for the log
    };

    // what the statistics say about the data. (Nothing is known while the file is opened.)
    struct Buffer {
        double end = 0;               // how far into the stream data is buffered, in seconds
        bool arriving = false;        // bytes come from the network
        bool waiting = false;         // playback waits for data (mpv's paused-for-cache)
    };

    // Did the stream really end, although a request failed and nothing came after it? Only very near its end (the last
    // piece may be missing). In a short video "30 seconds before the end" can be anywhere. Unknown length: no.
    inline bool realEnd(double position, double duration) {
        return duration > 0 && position >= duration - std::min(30.0, duration * 0.05);
    }

    class Watch {
    public:
        static constexpr double SETTLE = 0.6;      // answers from before a failure may still arrive this long after it
        static constexpr double NEW_DATA = 0.5;    // seconds of the stream that must arrive after it
        static constexpr double EMPTY = 2;         // waiting for data and nothing arriving for this long
        static constexpr double NOTHING_YET = 5;   // the same before the first picture (data is known not to arrive)
        static constexpr double OPENING = 10;      // ... while the file is opened (nothing is known)

        void reset() { *this = Watch(); }

        // Later failures of the same series change nothing, like the first error that is reported.
        void failed(const Failure &f, double now) {
            if (!open_) {
                failure_ = f;
                open_ = true;
                since_ = now;
            }
            last_ = now;
            base_ = -1;       // the data that counts as new starts after this one
        }

        // with every new statistic, while the file is open
        void buffer(const Buffer &b, double now) {
            if (b.arriving) {
                arrival_ = now;
            }
            if (b.waiting && waiting_ < 0) {
                waiting_ = now;
            } else if (!b.waiting) {
                waiting_ = -1;
            }
            if (!open_) {
                return;
            }
            if (base_ < 0 || now - last_ < SETTLE) {
                base_ = std::max(base_, b.end);
            } else if (b.end >= base_ + NEW_DATA) {
                open_ = false;
                failure_ = Failure();
            }
        }

        bool open() const { return open_; }

        const Failure &failure() const { return failure_; }

        // Playback cannot go on: it has to stop with failure(). `loaded`: the file is open (statistics exist);
        // `started`: a picture was shown.
        bool giveUp(bool loaded, bool started, double now) const {
            if (!open_) {
                return false;
            }
            if (!loaded) {
                return now - since_ >= OPENING;
            }
            const double quiet = now - std::max(since_, arrival_);   // nothing arrived for this long
            return started ? waiting_ >= 0 && now - waiting_ >= EMPTY && quiet >= EMPTY : quiet >= NOTHING_YET;
        }

    private:
        Failure failure_;
        bool open_ = false;
        double since_ = -1, last_ = -1;    // the first and the latest failure of the series
        double base_ = -1;                 // the end of the buffer after the latest one
        double arrival_ = -1;              // bytes last arrived
        double waiting_ = -1;              // playback has been waiting for data since
    };
}

#endif // PS4IPTV_PLAYER_REQUEST_FAILURE_H
