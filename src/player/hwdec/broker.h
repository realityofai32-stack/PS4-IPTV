// Experimental PS4 hardware H.264 decoding: the owner of the native decoder (libSceVideodec2).
//
// LIFECYCLE (designed against CE-36329-3: the failures seen in other PS4 projects came from opening and closing the
// decoder repeatedly and from freeing its memory while the GPU could still use it)
//   - ONE decoder for the whole app run, created on the first stream that uses it (sized for 1920 x 1088, level 5.1)
//     and never re-created: a new stream, a seek, a stream switch and a resolution change are a Reset, never a
//     close / open.
//   - Every native call runs on one worker thread with an 8 MiB stack (the decoder's own frames are large), one call
//     at a time, under a watchdog. A call that does not return in time is never retried or abandoned with its
//     memory: hardware decoding is switched off for the rest of the run and every stream is decoded in software.
//   - Memory (direct memory: CPU-coherent "onion" for the CPU-side buffers, the compressed input and the decoded
//     pictures; "garlic" for the decoder's GPU memory) is allocated before the decoder exists and is never freed
//     while the app runs. At app exit the decoder is deleted, then (50 ms later) its compute queue is released; the
//     memory goes with the process.
//   - Decoded pictures: each output buffer is Free, held by the Decoder (offered and accepted) or Ready (a picture
//     to copy). A buffer is offered again only when it is Free; a picture is copied out (into FFmpeg's frame) before
//     the next native call, so the decoder never writes into a picture being read. A native error, a picture in an
//     unknown buffer or a failed Reset make the ownership uncertain: hardware decoding stops for the run (no buffer
//     is reused, nothing is freed).
//   - Only progressive 8-bit 4:2:0 H.264 up to 1920 x 1088 is given to it (hwdec_core check); a stream starts at a
//     key frame (access units before it are skipped).
//
// CRASH GUARD: while hardware decoder work is under way (a stream, the self-test, the probe, the exit) a file exists
// (setMarkerPath) holding the native step being run, written and synced before each step (the first native call is
// recorded before it happens). The next start finds it after a crash (or a close from the system menu during such
// work), switches the setting off and reports the step (App). HWDEC-1-FIX1 wrote it only once the decoder existed, so
// its crash while creating the decoder left nothing and the setting stayed on.
//
// Thread use: open / decode / drain / copy / flush / close come from mpv's decoder thread (through the FFmpeg bridge,
// one at a time); status() from any thread; setEnabled / shutdown from the main thread.

#ifndef PS4IPTV_PLAYER_HWDEC_BROKER_H
#define PS4IPTV_PLAYER_HWDEC_BROKER_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "hwdec_core.h"
#include "videodec2_abi.h"

namespace hwdec {

    // NG13-FIX1: set by the app (the GPU side): one line about direct memory, logged when the decoder's set-up finds
    // too little (free in one piece; what the GPU side holds, frame pool included). nullptr: nothing is added.
    inline std::atomic<std::string (*)()> memoryNote{nullptr};

    // the native library and the memory it needs, as replaceable functions: the console's libSceVideodec2
    // (loadNative) or a test double
    struct Api {
        vd2::QueryComputeMemoryInfoFn queryComputeMemoryInfo = nullptr;
        vd2::AllocateComputeQueueFn allocateComputeQueue = nullptr;
        vd2::ReleaseComputeQueueFn releaseComputeQueue = nullptr;
        vd2::QueryDecoderMemoryInfoFn queryDecoderMemoryInfo = nullptr;
        vd2::CreateDecoderFn createDecoder = nullptr;
        vd2::DeleteDecoderFn deleteDecoder = nullptr;
        vd2::DecodeFn decode = nullptr;
        vd2::FlushFn flush = nullptr;
        vd2::ResetFn reset = nullptr;
        vd2::GetPictureInfoFn getPictureInfo = nullptr;              // optional
        vd2::QueryDecoderMemoryInfoFn queryHevcDecoderMemoryInfo = nullptr;   // optional: probe only
        // memory the decoder can reach: nullptr with *code set when it cannot be had
        void *(*allocate)(size_t size, size_t align, bool garlic, int32_t *code) = nullptr;
        void (*release)(void *p, size_t size) = nullptr;
        // optional, for the log: the largest free block of that memory and its total (bytes)
        void (*memoryInfo)(size_t *largestFree, size_t *total) = nullptr;
        std::string loadDetail;   // how the library was found (the log)
    };

    // the console: loads libSceVideodec2 (public system module 0xCF, no privilege changes) and resolves its functions
    bool loadNative(Api &out, Reason &why, std::string &detail);

    // the same in the self-test's two stages: the module, then its functions (each checked to lie in one of the
    // module's executable segments; report: what was found)
    bool loadModule(int &handle, Reason &why, std::string &detail);
    bool resolveSymbols(int handle, Api &out, Reason &why, std::string &detail, std::string &report);

    // What the decoder is created for. Playback always uses PLAYBACK_SHAPE; the self-test can choose another.
    struct Shape {
        const char *name;      // for the log
        int width;             // maxFrameWidth
        int height;            // maxFrameHeight
        int profile;           // profile_idc the decoder is configured for
        int level;             // level_idc (51 = 5.1)
        int dpbFrames;         // maxDpbFrameCount
        bool garlicPictures;   // decoded pictures in GPU (WC garlic) memory, as XCloud4; else CPU-coherent (onion)
    };

    // HWDEC-1 / FIX1 playback: 1920 x 1088, High, level 5.1, 16 reference frames, pictures in onion memory
    extern const Shape PLAYBACK_SHAPE;

    // one stage of the self-test
    struct TestStep {
        int stage = 0;          // 1..9 and 11 (10 = showing the picture: the screen)
        bool ok = false;
        bool finished = false;  // nothing follows (the last stage passed, or one failed)
        std::string text;       // what happened
    };

    // the self-test's picture (stage 9): yuv420p planes of the visible size
    struct TestPicture {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> y, u, v;
        uint64_t hash = 0;
        bool matches = false;   // bit for bit the picture FFmpeg decodes (testframes::Frame::pictureHash)
    };

    struct Picture {
        int width = 0;
        int height = 0;
        int64_t pts = INT64_MIN;
    };

    class Broker {
    public:
        static constexpr int OUTPUTS = 6;           // decoded picture buffers
        static constexpr int INPUTS = 2;            // compressed access unit buffers (rotated)
        static constexpr int ERROR_FRAMES_LIMIT = 8;   // error frames in a row before an error is reported
        static constexpr int RECORDED_CALLS = 3;       // a stream's first Decode / Flush calls in the crash guard's file

        static Broker &get();

        ~Broker();

        // the package has the decoder (PS4IPTV_HWDEC builds)
        void setBuilt(bool built);

        // Settings > Playback > Hardware decoding
        void setEnabled(bool on);

        // Settings > Playback > Hardware decoding: extended (hwdec_core.h, Plan); for the next streams
        void setExtended(bool on);

        // How many pictures the extended mode decodes at once (1 .. MAX_DEPTH, default 1). Above 1 only with the
        // result of this console's own pixel test (player/hwdec/depth.h). Less is used when memory is short. The
        // standard mode is never changed.
        // references (NG19-FIX1): the most the depth was proven with; a stream that needs more gets depth 1
        void setExtendedDepth(unsigned depth, int references = EXTENDED_MAX_DPB);
        // NG19-FIX1: the extended mode's lowest depth for playback (MIN_EXTENDED_DEPTH; Validation's depth steps: 1).
        // Below it, also after the memory retry, the stream is decoded in software (Reason::ExtendedSlow).
        void setExtendedFloor(unsigned depth);

        // The decoder could not keep up with the current video (player/speed_watch.h): shown as the reason for
        // software decoding until the next video.
        void noteTooSlow();

        // built, enabled, not stopped by a fault and no self-test in this run: mpv is told to use it (hwdec=ps4-copy)
        bool usable() const;

        // where the crash guard's file is written ("" = none)
        void setMarkerPath(const std::string &path);

        // tests: another native implementation (instead of loadNative), short watchdog times
        void useApi(const Api &api);

        void setTimeouts(double callSeconds, double setupSeconds);

        // a new stream; >= 0 is its session, -1 when it is decoded in software (why: for the log)
        int open(int profile, int level, int width, int height, const uint8_t *extradata, size_t extradataSize,
                 std::string &why);

        // see v7hw_bridge.h: 1 picture ready, 0 none, < 0 error
        int decode(int session, const uint8_t *au, size_t size, int64_t pts, Picture &out);

        int drain(int session, Picture &out);

        bool copy(int session, uint8_t *y, int lineY, uint8_t *u, int lineU, uint8_t *v, int lineV);

        void flush(int session);

        void close(int session);

        Status status() const;

        // app exit: the decoder deleted, then its compute queue released (memory left to the process)
        void shutdown();

        // Diagnostics: loads the library and asks what an H.264 (and, when the library has the functions, an HEVC)
        // decoder would need, without creating one. Lines for the log and the screen.
        std::string probe();

        // Diagnostics > Hardware decoder test (HWDEC-1-DIAG1): the playback path's own native steps, one stage per
        // testStep() call, each recorded in the crash guard's file and the log before it runs:
        //   1 load libSceVideodec2, 2 resolve and check its functions, 3 query the memory needs (nothing allocated),
        //   4 allocate and map every block, 5 the compute queue, 6 the decoder, 7 decode the test picture
        //   (testframes::FRAMES[frame]), 8 take the picture (Flush when Decode gave none), 9 copy it and compare it
        //   with FFmpeg's decoding (hash); 10 is the screen showing it; 11 the free direct memory query added in
        //   HWDEC-1-FIX1 (last on purpose: no proven implementation makes that call).
        // Only before any other hardware decoder work in the run; hardware playback stays off for the rest of it.
        bool testBegin(const Shape &shape, int frame, std::string &why);

        TestStep testStep(TestPicture &picture);

        // tests: forget everything (the next open starts from nothing)
        void resetForTests();

    private:
        struct Impl;
        Broker();

        std::unique_ptr<Impl> impl;
    };
}

#endif // PS4IPTV_PLAYER_HWDEC_BROKER_H
