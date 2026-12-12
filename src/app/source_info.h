// What the source list says about one stream (host-testable). Each text says where it comes from, and nothing is
// invented: a missing value is left out, and a stream that says nothing shows "Quality unknown".
//   title   the picture: resolution, codec, HDR, frame rate, bitrate. From the best-trusted source only (measured
//           while playing here, else the server's playlist, else what the source claims): they are never mixed. A
//           bitrate worked out from size / runtime is marked "≈".
//   detail  what only the source can say before it plays: audio, languages, subtitles, size, release type, add-on
//   status  the server's answer (when it was asked), then how well this console can be expected to play it

#ifndef PS4IPTV_APP_SOURCE_INFO_H
#define PS4IPTV_APP_SOURCE_INFO_H

#include <string>
#include <vector>

#include "stream_choice.h"

namespace sourceinfo {

    struct Info {
        std::string title;
        std::string detail;
        std::string status;
        streamfacts::Trust trust = streamfacts::Trust::Unknown;   // of the title
        bool problem = false;                                     // gone, refused, or not playable here
    };

    Info describe(const sources::StreamOption &option, const streamchoice::Context &context,
                  const quality::Verified *measured, bool withAddon);

    // "Measured here" / "Checked with the server" / "Stated by the source" / ""
    std::string trustText(streamfacts::Trust trust);

    // 1.0.0: what the source lists mark (never a promise that a stream plays, and nothing is hidden or blocked)
    //   Recommended  the automatic order's first (streamchoice::order: this console's fit, languages, resolution,
    //                bitrate, what played and failed lately), when it states a resolution and the console can be
    //                expected to play it (quality::Fit Good or Demanding)
    //   Best4K       the first 4K stream (2160 lines or more) of that order that is not the recommended one and that
    //                this build can decode (not Fit::Unsupported): for a viewer who wants 4K anyway
    // Only when there is more than one stream. One entry per position of `order`.
    enum class Badge { None, Recommended, Best4K };
    std::vector<Badge> badges(const std::vector<sources::StreamOption> &options, const std::vector<size_t> &order);

    // "Recommended for PS4" / "Best 4K option" / ""
    std::string badgeText(Badge badge);

    // a short display code of a language: "tur" -> "TR", "eng" -> "EN", "mul" -> "MULTI"
    std::string languageCode(const std::string &iso);
}

#endif // PS4IPTV_APP_SOURCE_INFO_H
