// NG17-FIX3: engineering-only frame capture of what the real-time processing hands to mpv (sources, made pictures,
// substitutes), for chosen moments of the Validation's capture steps. Never armed in playback or in a step that is
// judged on performance: those steps are measured without it.
//
// arm() reserves every buffer before the video starts (a fixed budget); offer() is called for each picture
// v7video_pull returns and copies it only inside the window, until the budget is used. Unarmed, offer() is one
// atomic load. The copy runs on the thread that pulls (mpv's filter thread): the capture step's own timing suffers,
// which is why such a step is never judged on its speed.

#ifndef PS4IPTV_PLAYER_ENHANCE_CAPTURE_H
#define PS4IPTV_PLAYER_ENHANCE_CAPTURE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "restoration.h"
#include "v7video_bridge.h"

namespace enhance {
    namespace capture {

        // NG18-FIX5: PairSource: one of the two sources a captured made picture was drawn from (once each, as drawn
        // from: restored when restoration shows it), so the PC can rebuild that made picture from the very same pair
        enum Kind { Source = 0, Made = 1, Substitute = 2, PairSource = 3 };

        struct Frame {
            double time = 0;            // its presentation time (media seconds)
            int kind = Source;
            uint64_t pair = 0;          // the source pair it belongs to (made pictures and substitutes)
            double phase = 0;           // between the pair's sources
            int quality = 0;            // the pair's quality (enhance::Quality)
            bool elsewhere = false;     // made on the graphics processor
            double capturedAt = 0;      // monotonic seconds when it was copied
            int width = 0, height = 0;
            std::vector<uint8_t> yuv;   // I420: width*height + 2 * (width/2)*(height/2)
            // NG18: a source picture's (also a substitute's) restoration; all zero = shown as decoded. NG18-FIX2: a
            // made picture carries its nearer source's (it is drawn from the restored sources)
            restoration::Strength restoration;
            bool restorationKnown = false;
            bool clean = false;         // NG18-FIX1: measured clean: shown as decoded, as restoration asks
        };

        // window [from, to) in media seconds, at most `budgetBytes` of pictures of width x height. false: the
        // memory could not be reserved (nothing is armed).
        bool arm(double from, double to, int width, int height, size_t budgetBytes);

        void disarm();

        // the pictures captured (and disarms)
        std::vector<Frame> take();

        // called by the session for each picture it returns. restoration: a source picture's (NG18), else nullptr
        void offer(const V7VideoFrames &frames, void *frame, double time, int kind, uint64_t pair, double phase,
                   int quality, bool elsewhere, const restoration::Strength *restoration = nullptr,
                   bool clean = false);

        // NG18-FIX5: is a picture at this time captured (armed, inside the window, room left)?
        bool wanted(double time);

        // NG18-FIX5: a source of a captured made picture of `pair` (which: 0 the first, 1 the second), at its own time;
        // left out if it is captured already as a source of the pair before or after (consecutive pairs share one)
        void offerSource(const V7VideoFrames &frames, void *frame, double time, uint64_t pair, int which,
                         const restoration::Strength *restoration = nullptr, bool clean = false);

        // a Y4M stream of the frames (one size: frames of another size are left out) and one text line per frame
        std::string y4m(const std::vector<Frame> &frames, double fps);
        std::string index(const std::vector<Frame> &frames);
    }
}

#endif // PS4IPTV_PLAYER_ENHANCE_CAPTURE_H
