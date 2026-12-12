// Experimental PS4 hardware H.264 decoding: the platform-free part (host-testable).
//
//   - which streams the hardware decoder is given (check): progressive 8-bit 4:2:0 H.264 (Baseline / Main / High),
//     at most 1920 x 1088 and level 5.1; everything else is decoded in software, as before
//   - the H.264 parameter set reader those checks need (parseSps, fromExtradata, inspect)
//   - the timestamps of the pictures (PtsQueue): the decoder returns pictures in display order without their
//     timestamps in its output record, so a picture takes the smallest timestamp still waiting
//   - the copy of a decoded NV12 picture into FFmpeg's 4:2:0 planar frame (copyNv12)
//   - why hardware decoding is not used (Reason), for the log and the player's technical information
//
// The native decoder itself (sceVideodec2, PS4 only) is player/hwdec/videodec2.*.

#ifndef PS4IPTV_PLAYER_HWDEC_CORE_H
#define PS4IPTV_PLAYER_HWDEC_CORE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hwdec {

    constexpr int MAX_WIDTH = 1920;
    constexpr int MAX_HEIGHT = 1088;
    constexpr int MAX_LEVEL = 51;            // the level the decoder is created for
    constexpr size_t MAX_AU_BYTES = 4u << 20;   // one access unit (a 1080p key frame at 60 Mbit/s is ~2 MB)

    // why the hardware decoder is not used (or stopped being used)
    enum class Reason {
        None,
        SettingOff,         // Settings > Playback > Hardware decoding is off
        NotInThisBuild,     // a package without the experimental decoder
        ModuleUnavailable,  // libSceVideodec2 could not be loaded
        SymbolsMissing,     // a decoder function is missing from the module
        ComputeQueueFailed, // the decoder's compute queue was refused
        MemoryFailed,       // its memory could not be allocated
        CreateFailed,       // the decoder was refused
        Busy,               // another stream holds the decoder
        Disabled,           // a fault earlier in this run: not used again until the app restarts
        Profile,            // not Baseline / Main / High (High 10, 4:2:2, 4:4:4 ...)
        BitDepth,           // more than 8 bits
        Chroma,             // not 4:2:0
        Interlaced,         // field / MBAFF coding
        TooLarge,           // above 1920 x 1088
        Level,              // above level 5.1
        AuTooLarge,         // an access unit above MAX_AU_BYTES
        DecodeError,        // the decoder reported an error
        Timeout,            // a decoder call did not return in time
        CopyFailed,         // a picture did not have the expected layout
        Codec,              // not H.264 (HEVC and others are decoded in software)
        References,         // more reference frames (or picture buffers) than the active mode takes
        LevelMode,          // level 5.0 / 5.1 needs the extended mode, which is off
        ReferencesMode,     // 5 to 8 reference frames need the extended mode, which is off
        FrameRate,          // the extended mode is too slow for more than 30 pictures a second
        Crop,               // cropped at the left, top or right edge
        Colour,             // full range, or colours other than BT.709
        NoSps,              // no readable sequence parameter set
        StreamFault,        // this stream stopped the hardware decoder; the next video may use it again
        TooSlow,            // the hardware decoder could not keep up with this video
        ExtendedSlow        // NG19-FIX1: the extended mode could only run below MIN_EXTENDED_DEPTH (too slow for playback)
    };

    // short English text for the log ("interlaced (field / MBAFF) coding")
    const char *reasonText(Reason r);

    // NG19-FIX1: the stream itself (or the mode it needs) rules the hardware decoder out: software decoding is the
    // expected path, not a fallback. False for faults, set-up failures, timeouts and anything that depends on the run.
    bool streamRulesOut(Reason r);

    // the localization key of a reason for the player's technical information ("hwdec.reason.interlaced")
    const char *reasonKey(Reason r);

    // what a sequence parameter set says
    struct Traits {
        bool valid = false;
        int profile = 0;           // profile_idc
        int level = 0;             // level_idc
        int chroma = 1;            // chroma_format_idc (1 = 4:2:0)
        int bitDepth = 8;          // luma bit depth
        bool progressive = true;   // frame_mbs_only_flag
        int codedWidth = 0;        // in samples (macroblocks x 16)
        int codedHeight = 0;
        int width = 0;             // visible (after cropping)
        int height = 0;
        int cropLeft = 0;          // in samples
        int cropTop = 0;
        int maxRefFrames = 0;      // max_num_ref_frames
        // from the optional VUI part (a damaged one leaves these at "unknown" and the rest usable)
        bool fullRange = false;
        int primaries = 2;         // 2 = unspecified
        int transfer = 2;
        int matrix = 2;
        double fps = 0;            // from the timing information, 0 = unknown
        int maxDecBuffering = -1;  // max_dec_frame_buffering, -1 = not stated
    };

    // The decoded picture buffer a conformant stream of this level and coded size may need, in frames: H.264 Table
    // A-1 MaxDpbMbs divided by the frame's macroblocks, at most 16 (0 for an unknown level).
    int levelDpbFrames(int level, int codedWidth, int codedHeight);

    // FNV-1a, 64 bits (the self-test's picture hash; the same function as scripts/hwtest/make-hwdec-test-frames.py)
    uint64_t fnv1a(const uint8_t *data, size_t size, uint64_t hash = 0xcbf29ce484222325ULL);

    // one SPS NAL unit (starting with its NAL header byte, emulation prevention bytes still in it)
    bool parseSps(const uint8_t *nal, size_t size, Traits &out);

    // the first SPS of a decoder's extradata: avcC (MP4 / Matroska) or Annex B (start codes)
    bool fromExtradata(const uint8_t *data, size_t size, Traits &out);

    // what an Annex B access unit holds
    struct AuInfo {
        bool idr = false;          // an IDR slice (nal_unit_type 5)
        bool slice = false;        // any coded slice (1 or 5)
        bool sps = false;          // a sequence parameter set (its traits in `traits`)
        Traits traits;
    };

    AuInfo inspect(const uint8_t *au, size_t size);

    // Reason::None when the hardware decoder may decode the stream
    Reason check(const Traits &t);

    // How the validated backend creates the decoder for a stream, or why it does not.
    //   - standard: 1 to 4 reference frames, level <= 4.2. The console-tested playback set-up: pipeline depth 4, a
    //     decoded picture buffer of 4, 8 output pictures. Never changed by the extended mode.
    //   - extended (experimental, its own setting): 5 to 8 pictures in the buffer and / or level 5.0 / 5.1, at most
    //     30 pictures a second. A buffer of max(4, needed). Output pictures: every picture the buffer may hold back
    //     for reordering, those in flight and two spare.
    //     Depth (pictures decoded at once): 1 is what the console decoder test used (8 references at 1080p: 37
    //     pictures a second, right pictures). Most of a picture's work is done by the processor, one picture after the
    //     other at depth 1: that was too slow for playback (NG2). The same clips decoded about 3 times as fast at depth
    //     4 in the standard mode. A depth above 1 is only used for playback when this console's own test found its
    //     pictures right (player/hwdec/depth.h).
    struct Plan {
        Reason reason = Reason::NoSps;   // None: use the decoder with the values below
        bool extended = false;
        unsigned pipeline = 4;
        int dpb = 4;
        int outputs = 8;
        std::string detail;              // English, for the log: "5 reference frames, level 4.0, 1920x818"

        bool ok() const { return reason == Reason::None; }
    };

    constexpr int EXTENDED_MAX_DPB = 8;
    constexpr unsigned MAX_DEPTH = 4;
    constexpr int MAX_OUTPUTS = 14;          // EXTENDED_MAX_DPB + MAX_DEPTH + 2

    // NG19-FIX1: playback takes the extended mode only at this depth or more. Measured on the console (NG8, NG19):
    // depth 1 decodes 29 - 31 pictures a second at 1080p with 5 - 8 references (12.7 at 40 Mbit/s), depth 2 51 - 53
    // (23 at 40 Mbit/s), depth 3 73 - 74 (37), while software decodes the same H.264 at 75 - 140; NG19's playback steps
    // at depth 1 lost 7 - 70 % of the pictures. Below it software decodes the stream. Validation's depth steps use 1.
    constexpr unsigned MIN_EXTENDED_DEPTH = 3;

    // extendedDepth: only for the extended mode (1 .. MAX_DEPTH, anything else is moved into that range).
    // minDepth: an extended plan below it is refused with Reason::ExtendedSlow.
    Plan plan(const Traits &t, bool allowExtended, unsigned extendedDepth = 1, unsigned minDepth = 1);

    // NG19-FIX1: the extended depth for this stream: the proven depth when the stream needs no more pictures in its
    // buffer (references, or reordering) than the test that proved it had, else 1
    unsigned depthFor(const Traits &t, unsigned provenDepth, int provenReferences);

    // a colour value the decoder path can show: BT.709 or not stated
    inline bool colourOk(int v) { return v == 1 || v == 2; }

    // the timestamps of access units given to the decoder, handed out smallest first (pictures leave the decoder in
    // display order); bounded: the oldest is dropped when full
    class PtsQueue {
    public:
        static constexpr size_t MAX = 64;

        void push(int64_t pts);

        // INT64_MIN when empty
        int64_t popSmallest();

        void clear() { items.clear(); }

        size_t size() const { return items.size(); }

    private:
        std::vector<int64_t> items;
    };

    // Copies the visible part of an NV12 picture (luma plane, then interleaved chroma at pitch * storedHeight) into
    // 8-bit 4:2:0 planes. left / top: the cropped samples (even), width / height: the visible size (even).
    // false when the picture does not fit the source it is said to be in (nothing is written then).
    bool copyNv12(const uint8_t *src, size_t srcBytes, int pitch, int storedHeight, int left, int top, int width,
                  int height, uint8_t *y, int lineY, uint8_t *u, int lineU, uint8_t *v, int lineV);

    // what the player's technical information and the log show (a copy: safe to read on the main thread)
    struct Status {
        bool built = false;            // this package has the decoder
        bool enabled = false;          // the setting is on
        bool loaded = false;           // the native decoder exists
        bool active = false;           // a stream is being decoded by it now
        Reason lastReason = Reason::None;   // the last stream it did not take / the fault that stopped it
        uint64_t sessions = 0;
        uint64_t pictures = 0;         // pictures it produced (every session)
        uint64_t sessionPictures = 0;  // in the current / last session
        uint64_t errors = 0;           // error frames and failed calls, this run (never a refused stream)
        uint64_t sessionErrors = 0;    // ... in the current / last session
        uint64_t refused = 0;          // streams left to software decoding by plan(), this run
        uint64_t setupFailures = 0;    // the decoder could not be created, this run
        int lastFault = 0;             // the native or V7 code of the last decode error
        bool extended = false;         // the current / last session used the extended mode
        int refs = 0;                  // the last stream looked at
        int level = 0;
        uint64_t resets = 0;
        uint64_t skipped = 0;          // access units dropped while waiting for a key frame
        double lastDecodeMs = 0;       // the last decode call
        double maxDecodeMs = 0;        // the slowest (current session)
        double avgDecodeMs = 0;        // average (current session). At depth 4 a call only hands a picture over: not
                                       // how long decoding takes
        double recentMs = 0;           // call and copy per picture, average of the last ones. While the decoder keeps
                                       // up it waits for nothing; at or above a picture's time it cannot keep up
        unsigned pipeline = 0;         // depth, buffer and output pictures of the current / last session
        int dpb = 0;
        int outputs = 0;
        uint64_t directBytes = 0;      // direct memory it took at most
        double copyMs = 0;             // average copy into the frame (current session)
        double decodeDispatchP95Ms = 0; // caller-to-codec-worker scheduling, excluding native work
        double copyDispatchP95Ms = 0;
        int width = 0;                 // the last picture
        int height = 0;
        std::string initError;         // the native step that failed, with its code ("CreateDecoder 0x80c10002")
    };
}

#endif // PS4IPTV_PLAYER_HWDEC_CORE_H
