// Decoding for the console test: how fast a decoder is, and whether two decoders make exactly the same pictures.
// Plain FFmpeg, without mpv, drawing or sound. Not a playback measurement.

#ifndef PS4IPTV_PLAYER_BENCH_DECODE_BENCH_H
#define PS4IPTV_PLAYER_BENCH_DECODE_BENCH_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct AVFrame;

namespace bench {

    struct DecodeRequest {
        std::string path;             // a local file
        std::string decoder;          // FFmpeg's name ("h264_ps4"); "" = FFmpeg's own for the codec
        int threads = 1;              // of FFmpeg's decoder
        int maxPictures = 0;          // 0 = all
        double maxSeconds = 30;       // stops (and reports what was decoded) after this time
        double startSeconds = 0;      // from the key frame before it
        bool hashes = false;          // one per picture (slow: never together with a speed measurement)
        std::function<void(const AVFrame *)> picture;   // each picture, in display order (may be empty)
    };

    struct DecodeResult {
        std::string error;            // "" = fine
        std::string codec, format;    // "hevc", "yuv420p10le"
        int width = 0, height = 0, pictures = 0;
        double sourceFps = 0;         // 0 = the file does not say
        double seconds = 0;           // from the first packet to the last picture
        double megabits = 0;          // of the video that was decoded
        bool complete = false;        // the end or maxPictures was reached
        std::vector<uint64_t> hashes;

        bool ok() const { return error.empty() && pictures > 0; }

        double fps() const { return seconds > 0 ? pictures / seconds : 0; }

        std::string text() const;     // one line for the log
    };

    // On any thread. cancel: stops soon (an error then).
    DecodeResult decode(const DecodeRequest &request, const std::atomic<bool> &cancel);

    // "" when both hashed the same pictures in the same order, else what differs ("picture 12 of 100 differs (3 in all)")
    std::string difference(const DecodeResult &expected, const DecodeResult &actual);
}

#endif // PS4IPTV_PLAYER_BENCH_DECODE_BENCH_H
