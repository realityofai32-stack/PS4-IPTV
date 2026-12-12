// How many pictures the hardware decoder's extended mode may decode at once (hwdec_core.h: Plan).
//
// The answer comes from this console's own test (the decoder steps of V7's console test): every picture of test videos
// with 5 to 8 reference frames, decoded at depth 2, 3 and 4, must be identical to the software decoder's. Without a
// valid result for exactly this firmware, console model and decoder version the depth is 1 (tested with up to 8
// references by the console decoder test).

#ifndef PS4IPTV_PLAYER_HWDEC_DEPTH_H
#define PS4IPTV_PLAYER_HWDEC_DEPTH_H

#include <string>

namespace hwdec {

    // Changes when the decoder's code changes in a way that could change its pictures: every earlier result is void.
    constexpr int DEPTH_TEST_VERSION = 2;

    struct DepthRecord {
        int version = 0;          // DEPTH_TEST_VERSION of the test
        std::string firmware;     // "13.02"
        bool neo = false;         // PS4 Pro
        int pictures = 0;         // compared at the proven depth
        int references = 0;       // the most references among the test videos
        unsigned proven = 1;      // the highest depth at which every picture of every test video was right

        std::string text() const;       // one line, what the file holds

        static DepthRecord parse(const std::string &text);   // {} when it is not a record
    };

    // the depth for playback (1 .. MAX_DEPTH): of this record on this console, else 1
    unsigned provenDepth(const DepthRecord &r, const std::string &firmware, bool neo);

    // NG19-FIX1: the most references the proven depth was tested with (a file that could not be set up at that depth
    // for want of direct memory is left out of the test); 0 without a valid record
    int provenReferences(const DepthRecord &r, const std::string &firmware, bool neo);
}

#endif // PS4IPTV_PLAYER_HWDEC_DEPTH_H
