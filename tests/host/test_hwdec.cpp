// Experimental PS4 hardware H.264 decoding, host side: the stream checks on real encoder parameter sets (x264 via the
// PC's FFmpeg: 1080p High, 720p Main, 360p Baseline, 1080i, High 10, High 4:2:2, 4K), access unit inspection, the
// timestamp order, the NV12 copy, and the broker's lifecycle against a simulated libSceVideodec2 (pictures held and
// returned in display order, Reset, Flush, native errors, a call that never returns, memory refused, a picture in a
// foreign buffer, error frames, the crash marker, the exit order) and the C functions FFmpeg's h264_ps4 calls.
// None of this runs the console's decoder: that needs the hardware round (docs/engineering/PS4_HARDWARE_DECODING.md).

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "../../src/player/bench/subtitle_text_check.h"
#include "../../src/player/hwdec/broker.h"
#include "../../src/player/hwdec/depth.h"
#include "../../src/player/hwdec/hwdec_core.h"
#include "../../src/player/speed_watch.h"
#include "../../src/player/hwdec/mpv_name.h"
#include "../../src/player/hwdec/test_frames.h"
#include "../../src/player/hwdec/v7hw_bridge.h"
#include "../../src/platform/fs.h"

using namespace hwdec;

namespace {

    std::vector<uint8_t> hex(const std::string &h) {
        std::vector<uint8_t> out;
        for (size_t i = 0; i + 1 < h.size(); i += 2) {
            out.push_back((uint8_t) strtol(h.substr(i, 2).c_str(), nullptr, 16));
        }
        return out;
    }

    // SPS NAL units written by x264 (FFmpeg 7 / libx264 on the PC), see the file comment
    const char *SPS_1080P = "67640028acd940780227e5c044000003000400000300c83c60c658";
    const char *SPS_720P_MAIN = "674d401feca02802dd80880000030008000003019078c18cb0";
    const char *SPS_360P_BASE = "6742c01ed900a02ff97011000003000100000300320f162e48";
    const char *SPS_1080I = "67640028acd94078044fde0220000003002000000643e2c5b2c0";
    const char *SPS_HIGH10 = "676e0028a6cd940780227e5c0440000003004000000c83c60c6580";
    const char *SPS_422 = "677a001fbcd9405005bb011000000300100000030320f1831960";
    const char *SPS_4K = "67640033acd9403c0043ec0440000003004000000c83c60c6580";
    const char *PPS = "68ebe3cb22c0";

    Traits traitsOf(const char *sps) {
        std::vector<uint8_t> b = hex(sps);
        Traits t;
        parseSps(b.data(), b.size(), t);
        return t;
    }

    void append(std::vector<uint8_t> &au, const std::vector<uint8_t> &nal) {
        static const uint8_t START[] = {0, 0, 0, 1};
        au.insert(au.end(), START, START + 4);
        au.insert(au.end(), nal.begin(), nal.end());
    }

    // an access unit: [SPS PPS] + an IDR or a non-IDR slice (the slice data is filler: the simulation does not parse it)
    std::vector<uint8_t> accessUnit(bool idr, const char *sps = nullptr) {
        std::vector<uint8_t> au;
        if (sps != nullptr) {
            append(au, hex(sps));
            append(au, hex(PPS));
        }
        std::vector<uint8_t> slice = {(uint8_t) (idr ? 0x65 : 0x41), 0x88, 0x84, 0x21, 0xa0};
        append(au, slice);
        return au;
    }

    // avcC extradata holding one SPS and one PPS
    std::vector<uint8_t> avcc(const char *sps) {
        std::vector<uint8_t> s = hex(sps), p = hex(PPS);
        std::vector<uint8_t> out = {1, s[1], s[2], s[3], 0xFF, 0xE1, (uint8_t) (s.size() >> 8), (uint8_t) s.size()};
        out.insert(out.end(), s.begin(), s.end());
        out.push_back(1);
        out.push_back((uint8_t) (p.size() >> 8));
        out.push_back((uint8_t) p.size());
        out.insert(out.end(), p.begin(), p.end());
        return out;
    }
}

TEST(hwdec_plan_standard_extended_and_reasons) {
    Traits p = traitsOf(SPS_1080P);
    CHECK(p.fps > 24.9 && p.fps < 25.1 && p.maxDecBuffering >= 1 && !p.fullRange && colourOk(p.matrix));
    for (bool ext: {false, true}) {   // the console-tested set-up does not depend on the extended setting
        Plan s = plan(p, ext);
        CHECK(s.ok() && !s.extended && s.pipeline == 4 && s.dpb == 4 && s.outputs == 8);
    }
    // Sintel: 1920x818 (bottom crop), level 4.0, 5 references
    Traits sintel = p;
    sintel.codedHeight = 832;
    sintel.height = 818;
    sintel.maxRefFrames = 5;
    sintel.fps = 24;
    sintel.maxDecBuffering = 5;
    CHECK(plan(sintel, false).reason == Reason::ReferencesMode);
    Plan e = plan(sintel, true);
    CHECK(e.ok() && e.extended && e.pipeline == 1 && e.dpb == 5 && e.outputs == 8);
    // NG1's 40 Mbit/s clip: level 5.0, 4 references
    Traits l50 = p;
    l50.level = 50;
    l50.maxRefFrames = 4;
    l50.fps = 23.976;
    l50.maxDecBuffering = 4;
    CHECK(plan(l50, false).reason == Reason::LevelMode && plan(l50, true).ok() && plan(l50, true).dpb == 4);
    // the buffer a stream declares counts, not only its references
    Traits reorder = l50;
    reorder.maxDecBuffering = 7;
    CHECK(plan(reorder, true).dpb == 7 && plan(reorder, true).outputs == 10);
    reorder.maxDecBuffering = 9;
    CHECK(plan(reorder, true).reason == Reason::References);
    Traits nine = sintel;
    nine.maxRefFrames = 9;
    CHECK(plan(nine, true).reason == Reason::References);
    nine.maxRefFrames = 0;
    CHECK(plan(nine, true).reason == Reason::References);
    Traits fast = l50;
    fast.fps = 50;
    CHECK(plan(fast, true).reason == Reason::FrameRate);
    fast.fps = 0;   // not stated
    CHECK(plan(fast, true).ok());
    Traits c = p;
    c.cropLeft = 2;
    CHECK(plan(c, true).reason == Reason::Crop);
    c = p;
    c.fullRange = true;
    CHECK(plan(c, false).reason == Reason::Colour);
    c = p;
    c.matrix = 9;
    CHECK(plan(c, false).reason == Reason::Colour);
    c.matrix = 1;
    CHECK(plan(c, false).ok());
    CHECK(plan(Traits(), true).reason == Reason::NoSps);
    CHECK(plan(traitsOf(SPS_1080I), true).reason == Reason::Interlaced);
    CHECK(plan(traitsOf(SPS_HIGH10), true).reason == Reason::Profile);
    CHECK(plan(traitsOf(SPS_4K), true).reason == Reason::TooLarge);
    // a damaged VUI leaves the rest of the parameter set usable and its own values unknown
    std::vector<uint8_t> cut = hex(SPS_1080P);
    bool sawUnknown = false;
    for (size_t n = cut.size() - 1; n > 12; n--) {
        Traits d;
        if (parseSps(cut.data(), n, d)) {
            CHECK(d.width == 1920 && d.height == 1080 && d.maxRefFrames == p.maxRefFrames);
            sawUnknown |= d.maxDecBuffering == -1;
        }
    }
    CHECK(sawUnknown);
    // every reason has its own text, and the misleading shared one is gone
    CHECK(std::string(reasonKey(Reason::ReferencesMode)) == "hwdec.reason.refs_mode");
    CHECK(std::string(reasonKey(Reason::Profile)) != reasonKey(Reason::BitDepth));
    CHECK(std::string(reasonKey(Reason::LevelMode)) != reasonKey(Reason::TooLarge));
}

TEST(hwdec_parameter_sets_and_checks) {
    Traits p = traitsOf(SPS_1080P);
    CHECK(p.valid && p.profile == 100 && p.level == 40 && p.chroma == 1 && p.bitDepth == 8 && p.progressive);
    CHECK(p.codedWidth == 1920 && p.codedHeight == 1088 && p.width == 1920 && p.height == 1080 && p.cropTop == 0);
    CHECK(hwdec::check(p) == Reason::None);
    Traits m = traitsOf(SPS_720P_MAIN);
    CHECK(m.valid && m.profile == 77 && m.width == 1280 && m.height == 720 && hwdec::check(m) == Reason::None);
    Traits b = traitsOf(SPS_360P_BASE);
    CHECK(b.valid && b.profile == 66 && b.codedHeight == 368 && b.height == 360 && hwdec::check(b) == Reason::None);
    Traits i = traitsOf(SPS_1080I);
    CHECK(i.valid && !i.progressive && i.codedHeight == 1088 && i.height == 1080 && hwdec::check(i) == Reason::Interlaced);
    Traits h10 = traitsOf(SPS_HIGH10);
    CHECK(h10.valid && h10.profile == 110 && h10.bitDepth == 10 && hwdec::check(h10) == Reason::Profile);
    Traits c422 = traitsOf(SPS_422);
    CHECK(c422.valid && c422.profile == 122 && c422.chroma == 2 && hwdec::check(c422) == Reason::Profile);
    Traits uhd = traitsOf(SPS_4K);
    CHECK(uhd.valid && uhd.width == 3840 && uhd.height == 2160 && hwdec::check(uhd) == Reason::TooLarge);
    // a High 10 profile id with 8-bit content would still be refused by profile; an 8-bit High stream above 5.1:
    Traits lvl = p;
    lvl.level = 52;
    CHECK(hwdec::check(lvl) == Reason::Level);
    CHECK(hwdec::check(Traits()) == Reason::None);   // nothing known yet: the stream's own parameter sets decide

    // extradata: avcC (MP4 / Matroska) and Annex B (TS)
    Traits fromAvcc, fromAnnexB;
    std::vector<uint8_t> x = avcc(SPS_1080I);
    CHECK(fromExtradata(x.data(), x.size(), fromAvcc) && !fromAvcc.progressive);
    std::vector<uint8_t> a = accessUnit(true, SPS_720P_MAIN);
    CHECK(fromExtradata(a.data(), a.size(), fromAnnexB) && fromAnnexB.width == 1280);
    CHECK(!fromExtradata(nullptr, 0, fromAnnexB));
    // damaged parameter sets are refused, never read past their end
    std::vector<uint8_t> cut = hex(SPS_1080P);
    cut.resize(6);
    Traits t;
    CHECK(!parseSps(cut.data(), cut.size(), t));
    std::vector<uint8_t> junk(64, 0xFF);
    junk[0] = 0x67;
    CHECK(!parseSps(junk.data(), junk.size(), t));

    AuInfo idr = inspect(a.data(), a.size());
    CHECK(idr.idr && idr.slice && idr.sps && idr.traits.height == 720);
    std::vector<uint8_t> np = accessUnit(false);
    AuInfo p2 = inspect(np.data(), np.size());
    CHECK(!p2.idr && p2.slice && !p2.sps);
    // 3-byte start codes too
    std::vector<uint8_t> three = {0, 0, 1, 0x65, 0x88, 0, 0, 1, 0x41, 0x9a};
    AuInfo t3 = inspect(three.data(), three.size());
    CHECK(t3.idr && t3.slice);
}

TEST(hwdec_timestamps_and_copy) {
    PtsQueue q;
    for (int64_t v: {0, 3, 1, 2}) {
        q.push(v);
    }
    q.push(INT64_MIN);   // no timestamp: not queued
    CHECK(q.size() == 4 && q.popSmallest() == 0 && q.popSmallest() == 1 && q.popSmallest() == 2 && q.popSmallest() == 3);
    CHECK(q.popSmallest() == INT64_MIN);
    for (int k = 0; k < (int) PtsQueue::MAX + 10; k++) {
        q.push(k);
    }
    CHECK(q.size() == PtsQueue::MAX && q.popSmallest() == 10);   // the oldest dropped

    // a 64x36 picture stored with pitch 80 and 40 rows, visible 60x32 from (2, 2)
    const int pitch = 80, rows = 40;
    std::vector<uint8_t> src((size_t) pitch * rows * 3 / 2);
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < pitch; c++) {
            src[(size_t) r * pitch + c] = (uint8_t) (r * 3 + c);
        }
    }
    for (int r = 0; r < rows / 2; r++) {
        for (int c = 0; c < pitch / 2; c++) {
            src[(size_t) pitch * rows + (size_t) r * pitch + 2 * c] = (uint8_t) (100 + r);
            src[(size_t) pitch * rows + (size_t) r * pitch + 2 * c + 1] = (uint8_t) (200 + c);
        }
    }
    std::vector<uint8_t> y(64 * 32), u(32 * 16), v(32 * 16);
    CHECK(copyNv12(src.data(), src.size(), pitch, rows, 2, 2, 60, 32, y.data(), 64, u.data(), 32, v.data(), 32));
    CHECK(y[0] == (uint8_t) (2 * 3 + 2) && y[64 + 5] == (uint8_t) (3 * 3 + 7));
    CHECK(u[0] == 101 && v[0] == 201 && u[32 * 3] == 104 && v[29] == 230);
    // refused: odd crop, outside the source, destination too narrow, source too small
    CHECK(!copyNv12(src.data(), src.size(), pitch, rows, 1, 2, 60, 32, y.data(), 64, u.data(), 32, v.data(), 32));
    CHECK(!copyNv12(src.data(), src.size(), pitch, rows, 30, 2, 60, 32, y.data(), 64, u.data(), 32, v.data(), 32));
    CHECK(!copyNv12(src.data(), src.size(), pitch, rows, 0, 0, 60, 32, y.data(), 40, u.data(), 32, v.data(), 32));
    CHECK(!copyNv12(src.data(), 100, pitch, rows, 0, 0, 60, 32, y.data(), 64, u.data(), 32, v.data(), 32));
}

// ---------------------------------------------------------------------------------------------- the simulation
namespace fake {
    struct Held {
        int64_t pts;
        void *buffer;
    };

    struct State {
        int queues = 0, released = 0, created = 0, deleted = 0, resets = 0, decodes = 0;
        int32_t decodeRc = 0;
        double hangSeconds = 0;
        int allocs = 0;
        int failFrom = -1;           // the allocation (0-based) from which memory is refused (-1 = never)
        bool foreign = false;
        bool errorFrames = false;
        int32_t createRc = 0;
        int picW = 1920, picH = 1088;            // the pictures it "decodes" (and the decoder size it expects)
        std::string markerPath;                  // the crash guard's file: what each native call finds in it
        std::string markerAtQueue, markerAtCreate, markerAtDecode;
        int delay = 1;               // pictures held before the first comes out (display order)
        std::vector<Held> held;
        std::vector<std::string> order;
        uint8_t foreignBuffer[16] = {};
    };

    State st;
    std::atomic<int> decodeCalls{0};   // decode() calls that returned, also one that the broker gave up waiting for
    std::vector<void *> allocations;   // the simulated direct memory: freed by the tests between runs (the broker,
                                       // like the console build, never frees it while it runs)

    void releaseAll() {
        for (void *p: allocations) {
            free(p);
        }
        allocations.clear();
    }

    int32_t queryCompute(vd2::ComputeMemoryInfo *m) {
        m->cpuGpuMemorySize = 4096;
        return 0;
    }

    std::string marker() {
        std::string text;
        if (!st.markerPath.empty()) {
            fs::readFile(st.markerPath, text, 4096);
        }
        return text;
    }

    int32_t allocQueue(const vd2::ComputeConfigInfo *, const vd2::ComputeMemoryInfo *m, void **q) {
        st.markerAtQueue = marker();
        st.queues++;
        st.order.push_back("queue");
        *q = m->pCpuGpuMemory;   // any non-null handle
        return 0;
    }

    int32_t releaseQueue(void *) {
        st.released++;
        st.order.push_back("release-queue");
        return 0;
    }

    int32_t queryDecoder(const vd2::DecoderConfigInfo *c, vd2::DecoderMemoryInfo *m) {
        m->cpuMemorySize = 1024;
        m->gpuMemorySize = 2048;
        m->cpuGpuMemorySize = 1024;
        m->maxFrameBufferSize = (size_t) c->maxFrameWidth * (size_t) c->maxFrameHeight * 3 / 2 + 4096;
        m->frameBufferAlignment = 256;
        return 0;
    }

    int32_t create(const vd2::DecoderConfigInfo *c, const vd2::DecoderMemoryInfo *m, void **d) {
        st.markerAtCreate = marker();
        if (st.createRc != 0) {
            return st.createRc;
        }
        st.created++;
        st.order.push_back("create");
        CHECK(c->codecType == vd2::CODEC_AVC && c->maxFrameWidth == st.picW && c->maxFrameHeight == st.picH);
        CHECK(c->computeQueue != nullptr);   // created with the queue
        CHECK(m->pCpuMemory != nullptr && m->pGpuMemory != nullptr && m->pCpuGpuMemory != nullptr);
        *d = m->pCpuMemory;
        return 0;
    }

    int32_t del(void *) {
        st.deleted++;
        st.order.push_back("delete");
        return 0;
    }

    void picture(void *buffer, int64_t pts) {
        auto *p = (uint8_t *) buffer;
        size_t luma = (size_t) st.picW * (size_t) st.picH;
        memset(p, (int) (pts & 0xFF), luma);
        for (size_t k = 0; k < luma / 2; k += 2) {
            p[luma + k] = 0x40;
            p[luma + k + 1] = 0xC0;
        }
    }

    bool output(vd2::OutputInfo *out) {
        if (st.held.empty()) {
            return false;
        }
        auto it = std::min_element(st.held.begin(), st.held.end(), [](const Held &a, const Held &b) {
            return a.pts < b.pts;
        });
        out->isValid = true;
        out->isErrorFrame = st.errorFrames;
        out->pictureCount = 1;
        out->codecType = vd2::CODEC_AVC;
        out->frameWidth = (uint32_t) st.picW;
        out->framePitch = (uint32_t) st.picW;
        out->frameHeight = (uint32_t) st.picH;
        out->pFrameBuffer = st.foreign ? st.foreignBuffer : it->buffer;
        out->frameBufferSize = (size_t) st.picW * (size_t) st.picH * 3 / 2;
        st.held.erase(it);
        return true;
    }

    int32_t decode(void *, const vd2::InputData *in, vd2::FrameBuffer *fb, vd2::OutputInfo *out) {
        if (st.decodes == 0) {
            st.markerAtDecode = marker();
        }
        st.decodes++;
        struct Done {   // after everything that this call does
            ~Done() { decodeCalls.fetch_add(1, std::memory_order_release); }
        } done;
        if (st.hangSeconds > 0) {
            std::this_thread::sleep_for(std::chrono::duration<double>(st.hangSeconds));
        }
        if (st.decodeRc != 0) {
            return st.decodeRc;
        }
        CHECK(in->thisSize == sizeof(vd2::InputData) && in->pAuData != nullptr && in->auSize > 0);
        picture(fb->pFrameBuffer, (int64_t) in->ptsData);
        fb->isAccepted = true;
        st.held.push_back({(int64_t) in->ptsData, fb->pFrameBuffer});
        if ((int) st.held.size() > st.delay) {
            output(out);
        }
        return 0;
    }

    int32_t flush(void *, vd2::FrameBuffer *fb, vd2::OutputInfo *out) {
        fb->isAccepted = false;
        output(out);
        return 0;
    }

    int32_t reset(void *) {
        st.resets++;
        st.order.push_back("reset");
        st.held.clear();
        return 0;
    }

    void *allocate(size_t size, size_t, bool, int32_t *code) {
        if (st.failFrom >= 0 && st.allocs++ >= st.failFrom) {
            *code = -2;
            return nullptr;
        }
        void *p = calloc(1, size);
        allocations.push_back(p);
        return p;
    }

    void release(void *p, size_t) {
        free(p);
    }

    Api api() {
        Api a;
        a.queryComputeMemoryInfo = queryCompute;
        a.allocateComputeQueue = allocQueue;
        a.releaseComputeQueue = releaseQueue;
        a.queryDecoderMemoryInfo = queryDecoder;
        a.createDecoder = create;
        a.deleteDecoder = del;
        a.decode = decode;
        a.flush = flush;
        a.reset = reset;
        a.allocate = allocate;
        a.release = release;
        a.loadDetail = "simulation";
        return a;
    }

    Broker &fresh() {
        Broker &b = Broker::get();
        b.resetForTests();   // the previous broker (and its decoder thread) first, then its memory
        releaseAll();
        st = State();
        b.useApi(api());
        b.setBuilt(true);
        b.setEnabled(true);
        b.setTimeouts(1.0, 1.0);
        return b;
    }
}

TEST(hwdec_broker_lifecycle) {
    Broker &b = fake::fresh();
    std::string why;
    std::vector<uint8_t> extra = avcc(SPS_1080P);
    const char *base = std::getenv("PS4IPTV_TEST_TMP");
    std::string marker = fs::join(base ? base : ".", "hwdec_marker_test.txt");
    fs::removeFile(marker);
    b.setMarkerPath(marker);
    fake::st.markerPath = marker;
    int s = b.open(100, 40, 1920, 1080, extra.data(), extra.size(), why);
    CHECK(s >= 0 && fake::st.created == 1 && fake::st.queues == 1);
    CHECK(fs::exists(marker));   // the crash guard's file while a stream is decoded in hardware
    // written before each native call (HWDEC-1-FIX1 wrote it only after the decoder existed): a crash inside
    // AllocateComputeQueue or CreateDecoder leaves that step for the next start
    CHECK(fake::st.markerAtQueue == "session 1: AllocateComputeQueue\n");
    CHECK(fake::st.markerAtCreate == "session 1: CreateDecoder\n");
    std::string text;
    CHECK(fs::readFile(marker, text, 4096) && text == "session 1: decoding (the first access unit next)\n");
    CHECK(b.status().loaded && b.status().active);
    // a second stream while this one holds the decoder: software
    CHECK(b.open(100, 40, 1920, 1080, extra.data(), extra.size(), why) < 0 && b.status().lastReason == Reason::Busy);

    Picture pic;
    std::vector<uint8_t> p = accessUnit(false);
    std::vector<uint8_t> k = accessUnit(true, SPS_1080P);
    // before the first key frame: skipped, the decoder is not called
    CHECK(b.decode(s, p.data(), p.size(), 7, pic) == 0 && fake::st.decodes == 0 && b.status().skipped == 1);
    // decode order 0 (key), 3, 1, 2 -> pictures in display order 0, 1, 2, then 3 at the end
    CHECK(b.decode(s, k.data(), k.size(), 0, pic) == 0);
    CHECK(fake::st.markerAtDecode.find("session 1: Decode (call 1, ") == 0);
    std::vector<int64_t> shown;
    for (int64_t ts: {3, 1, 2}) {
        if (b.decode(s, p.data(), p.size(), ts, pic) == 1) {
            shown.push_back(pic.pts);
            CHECK(pic.width == 1920 && pic.height == 1080);
            std::vector<uint8_t> y(1920 * 1080), u(960 * 540), v(960 * 540);
            CHECK(b.copy(s, y.data(), 1920, u.data(), 960, v.data(), 960));
            CHECK(y[0] == (uint8_t) pic.pts && y[1920 * 1079 + 1919] == (uint8_t) pic.pts && u[0] == 0x40 && v[100] == 0xC0);
        }
    }
    while (b.drain(s, pic) == 1) {
        shown.push_back(pic.pts);
        std::vector<uint8_t> y(1920 * 1080), u(960 * 540), v(960 * 540);
        CHECK(b.copy(s, y.data(), 1920, u.data(), 960, v.data(), 960));
    }
    CHECK(shown == std::vector<int64_t>({0, 1, 2, 3}));
    // past the first calls the file says so (one write, not one per picture)
    CHECK(fs::readFile(marker, text, 4096) && text.find("session 1: decoding (calls after the first 3") == 0);
    CHECK(b.status().sessionPictures == 4);
    // a seek: Reset, then the next key frame
    int resets = fake::st.resets;
    b.flush(s);
    CHECK(fake::st.resets == resets + 1);
    CHECK(b.decode(s, p.data(), p.size(), 10, pic) == 0 && b.status().skipped == 2);
    // a new picture size inside the stream (adaptive streaming): Reset at that key frame, decoding goes on
    std::vector<uint8_t> k720 = accessUnit(true, SPS_720P_MAIN);
    CHECK(b.decode(s, k.data(), k.size(), 20, pic) == 0);
    resets = fake::st.resets;
    b.decode(s, k720.data(), k720.size(), 30, pic);
    CHECK(fake::st.resets == resets + 1);
    // the stream changes to a format the hardware does not take: errors (mpv switches to software)
    std::vector<uint8_t> k10 = accessUnit(true, SPS_HIGH10);
    CHECK(b.decode(s, k10.data(), k10.size(), 40, pic) < 0 && b.status().lastReason == Reason::Profile);
    CHECK(b.decode(s, p.data(), p.size(), 41, pic) < 0);
    b.close(s);
    CHECK(!fs::exists(marker) && !b.status().active);
    // the next stream: the same decoder, Reset, never re-created
    int s2 = b.open(0, 0, 1280, 720, nullptr, 0, why);
    CHECK(s2 > s && fake::st.created == 1 && fake::st.queues == 1);
    b.close(s2);
    // exit: Delete, then the compute queue
    b.shutdown();
    CHECK(fake::st.deleted == 1 && fake::st.released == 1);
    CHECK(fake::st.order.size() >= 2 && fake::st.order[fake::st.order.size() - 2] == "delete"
          && fake::st.order.back() == "release-queue");
    b.resetForTests();
    fake::releaseAll();
}

TEST(hwdec_broker_refusals_and_faults) {
    std::string why;
    Picture pic;
    std::vector<uint8_t> k = accessUnit(true, SPS_1080P);
    // the setting off / not in the build
    Broker &off = fake::fresh();
    off.setEnabled(false);
    CHECK(off.open(100, 40, 1920, 1080, nullptr, 0, why) < 0 && off.status().lastReason == Reason::SettingOff);
    off.setEnabled(true);
    off.setBuilt(false);
    CHECK(off.open(100, 40, 1920, 1080, nullptr, 0, why) < 0 && !off.usable());
    // streams it does not take, from the container's extradata or what FFmpeg says
    Broker &b = fake::fresh();
    std::vector<uint8_t> inter = avcc(SPS_1080I);
    CHECK(b.open(100, 40, 1920, 1080, inter.data(), inter.size(), why) < 0 && b.status().lastReason == Reason::Interlaced);
    CHECK(b.open(110, 40, 1920, 1080, nullptr, 0, why) < 0 && b.status().lastReason == Reason::Profile);
    CHECK(b.open(100, 51, 3840, 2160, nullptr, 0, why) < 0 && b.status().lastReason == Reason::TooLarge);
    CHECK(fake::st.created == 0);   // nothing was created for them
    CHECK(b.usable());

    // memory refused: every block is allocated before the compute queue, so no queue exists; nothing created,
    // stopped for the run
    fake::fresh();
    fake::st.failFrom = 1;
    CHECK(b.open(100, 40, 1920, 1080, nullptr, 0, why) < 0 && fake::st.created == 0 && fake::st.queues == 0);
    CHECK(!b.usable() && b.status().lastReason == Reason::MemoryFailed && !b.status().initError.empty());
    fake::st.failFrom = -1;
    CHECK(b.open(100, 40, 1920, 1080, nullptr, 0, why) < 0 && b.status().lastReason == Reason::Disabled);

    // CreateDecoder fails: the queue (no decoder ever used it) is released, stopped for the run
    fake::fresh();
    fake::st.createRc = (int32_t) 0x80c10001;
    CHECK(b.open(100, 40, 1920, 1080, nullptr, 0, why) < 0 && fake::st.queues == 1 && fake::st.released == 1);
    CHECK(!b.usable() && b.status().lastReason == Reason::CreateFailed);

    // a native error: ownership of the buffers unknown -> stopped for the run, nothing is reused
    fake::fresh();
    int s = b.open(100, 40, 1920, 1080, nullptr, 0, why);
    fake::st.decodeRc = (int32_t) 0x80c10002;
    CHECK(s >= 0 && b.decode(s, k.data(), k.size(), 0, pic) < 0 && !b.usable());
    CHECK(b.decode(s, k.data(), k.size(), 1, pic) < 0 && fake::st.decodes == 1);   // never called again
    b.close(s);
    CHECK(b.open(100, 40, 1920, 1080, nullptr, 0, why) < 0);

    // a picture in a buffer the decoder did not hold
    fake::fresh();
    s = b.open(100, 40, 1920, 1080, nullptr, 0, why);
    fake::st.foreign = true;
    fake::st.delay = 0;
    CHECK(b.decode(s, k.data(), k.size(), 0, pic) < 0 && b.status().lastReason == Reason::CopyFailed && !b.usable());

    // error frames: dropped, counted; a stream that keeps failing reports an error
    fake::fresh();
    s = b.open(100, 40, 1920, 1080, nullptr, 0, why);
    fake::st.errorFrames = true;
    fake::st.delay = 0;
    int zeros = 0, errors = 0;
    for (int i = 0; i < Broker::ERROR_FRAMES_LIMIT; i++) {
        int r = b.decode(s, k.data(), k.size(), i, pic);
        zeros += r == 0;
        errors += r < 0;
    }
    CHECK(zeros == Broker::ERROR_FRAMES_LIMIT - 1 && errors == 1 && b.status().errors == (uint64_t) Broker::ERROR_FRAMES_LIMIT);
    CHECK(b.usable());   // error frames are the stream's fault, not the decoder's
    b.close(s);

    // a call that does not return in time: never retried, stopped for the run, the thread left alone
    fake::fresh();
    b.setTimeouts(0.2, 1.0);
    s = b.open(100, 40, 1920, 1080, nullptr, 0, why);
    fake::st.hangSeconds = 0.6;
    const int calls = fake::decodeCalls.load();
    CHECK(s >= 0 && b.decode(s, k.data(), k.size(), 0, pic) < 0);
    CHECK(!b.usable() && b.status().lastReason == Reason::Timeout);
    b.shutdown();   // no Delete through a stuck thread
    CHECK(fake::st.deleted == 0);
    // the simulated call ends before the next test; it still uses `st` until then
    for (int i = 0; i < 1000 && fake::decodeCalls.load(std::memory_order_acquire) == calls; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(fake::decodeCalls.load() == calls + 1);
    fake::st.hangSeconds = 0;
    b.resetForTests();
    fake::releaseAll();
}

TEST(hwdec_ffmpeg_bridge) {
    fake::fresh();
    std::vector<uint8_t> extra = avcc(SPS_720P_MAIN);
    V7HwStream st{77, 31, 1280, 720, extra.data(), (int) extra.size()};
    char why[64];
    int s = v7hw_open(&st, why, sizeof(why));
    CHECK(s >= 0);
    std::vector<uint8_t> k = accessUnit(true, SPS_720P_MAIN);
    V7HwPicture pic;
    CHECK(v7hw_decode(s, k.data(), (int) k.size(), 90000, &pic) == 0);
    CHECK(v7hw_drain(s, &pic) == 1 && pic.pts == 90000 && pic.width == 1280 && pic.height == 720);
    std::vector<uint8_t> y(1280 * 720), u(640 * 360), v(640 * 360);
    CHECK(v7hw_copy(s, y.data(), 1280, u.data(), 640, v.data(), 640) == 0 && y[5] == (uint8_t) 90000);
    CHECK(v7hw_copy(s, y.data(), 1280, u.data(), 640, v.data(), 640) < 0);   // copied once
    CHECK(v7hw_drain(s, &pic) == 0);
    v7hw_flush(s);
    v7hw_close(s);
    // a refused stream says why
    std::vector<uint8_t> inter = avcc(SPS_1080I);
    V7HwStream si{100, 40, 1920, 1080, inter.data(), (int) inter.size()};
    CHECK(v7hw_open(&si, why, sizeof(why)) < 0 && std::string(why).find("interlaced") == 0);
    Broker::get().resetForTests();
    fake::releaseAll();
}

// The name the app gives mpv (--hwdec) and reads back (hwdec-current) must be mpv's own name for the h264_ps4 wrapper.
// mpv 0.34.1 (video/decode/vd_lavc.c, add_all_hwdec_methods / add_hwdec_item) lists a decoder with
// AV_CODEC_CAP_HARDWARE, a wrapper name and no hardware configurations once, as "<wrapper>-copy" (full name
// "<decoder>-<wrapper>-copy"); --hwdec has to match one of the two exactly. HWDEC-1 asked for "ps4", so mpv never
// tried the decoder (console log 2026-11-28: no hardware decoder line in five playbacks with the setting on).
TEST(hwdec_mpv_method_name_matches_the_ffmpeg_wrapper) {
    const char *src = std::getenv("PS4IPTV_SOURCE_DIR");   // <repo>/src
    std::string c;
    CHECK(fs::readFile(std::string(src ? src : "src") + "/../scripts/ffmpeg-hwdec/ps4dec.c", c, 1u << 20));
    auto field = [&c](const char *name) {
        size_t at = c.find(name);
        size_t open = at == std::string::npos ? at : c.find('"', at);
        size_t close = open == std::string::npos ? open : c.find('"', open + 1);
        return close == std::string::npos ? std::string() : c.substr(open + 1, close - open - 1);
    };
    std::string wrapper = field(".wrapper_name");
    std::string decoder = field(".name ");
    CHECK(wrapper == "ps4");
    CHECK(decoder == "h264_ps4");
    CHECK(c.find("AV_CODEC_CAP_HARDWARE") != std::string::npos);
    CHECK(c.find(".hw_configs") == std::string::npos);   // with hardware configurations mpv names it differently
    CHECK(std::string(MPV_HWDEC_PS4) == wrapper + "-copy");
    CHECK(std::string(MPV_HWDEC_PS4) != "ps4");
}

// HWDEC-1-DIAG1: the decoded picture buffer a stream may need, the self-test's hash and its known pictures
TEST(hwdec_dpb_hash_and_test_pictures) {
    // H.264 Table A-1: 1080p (8160 macroblocks) needs 4 frames at level 4.x, 13 at 5.0, 16 (22 capped) at 5.1
    CHECK(levelDpbFrames(41, 1920, 1088) == 4 && levelDpbFrames(42, 1920, 1088) == 4);
    CHECK(levelDpbFrames(50, 1920, 1088) == 13 && levelDpbFrames(51, 1920, 1088) == 16);
    CHECK(levelDpbFrames(30, 640, 368) == 8 && levelDpbFrames(31, 1280, 720) == 5);
    CHECK(levelDpbFrames(99, 1920, 1088) == 0 && levelDpbFrames(41, 0, 0) == 0);
    // FNV-1a 64 (the same function as scripts/hwtest/make-hwdec-test-frames.py)
    const uint8_t a = 'a';
    CHECK(fnv1a(nullptr, 0) == 0xcbf29ce484222325ULL && fnv1a(&a, 1) == 0xaf63dc4c8601ec8cULL);
    // each test picture is one key frame whose parameter set matches its table entry and passes the stream checks
    for (const auto &f: testframes::FRAMES) {
        AuInfo au = inspect(f.data, f.size);
        CHECK(au.idr && au.sps && au.traits.valid);
        CHECK(au.traits.width == f.width && au.traits.height == f.height);
        CHECK(au.traits.profile == f.profile && au.traits.level == f.level);
        CHECK(au.traits.maxRefFrames <= 16);
        CHECK(hwdec::check(au.traits) == Reason::None);
    }
}

// The self-test runs the playback path's steps one by one, records each in the crash guard's file before it runs,
// and keeps hardware playback off for the rest of the run
TEST(hwdec_self_test_stages) {
    Broker &b = fake::fresh();
    const char *base = std::getenv("PS4IPTV_TEST_TMP");
    std::string marker = fs::join(base ? base : ".", "hwdec_selftest_marker.txt");
    fs::removeFile(marker);
    b.setMarkerPath(marker);
    fake::st.markerPath = marker;
    fake::st.picW = 640;
    fake::st.picH = 368;
    Shape small = {"small", 640, 368, 66, 30, 4, true};
    std::string why;
    CHECK(b.testBegin(small, 0, why));
    CHECK(!b.testBegin(small, 0, why) && !why.empty());   // once per run
    CHECK(!b.usable());   // no hardware playback after a self-test in this run
    TestPicture pic;
    std::vector<int> stages;
    TestStep r;
    for (int i = 0; i < 12; i++) {
        r = b.testStep(pic);
        stages.push_back(r.stage);
        CHECK(r.ok);
        if (r.finished) {
            break;
        }
    }
    CHECK(stages == std::vector<int>({1, 2, 3, 4, 5, 6, 7, 8, 9, 11}));
    CHECK(r.finished && r.text == "not available in this build");
    CHECK(fake::st.queues == 1 && fake::st.created == 1);
    CHECK(fake::st.markerAtQueue == "self-test small: AllocateComputeQueue\n");
    CHECK(fake::st.markerAtCreate == "self-test small: CreateDecoder\n");
    // the copied picture: the simulated decoder's pattern, so not FFmpeg's colour bars
    CHECK(pic.width == 640 && pic.height == 368 && pic.y.size() == 640u * 368u && pic.u.size() == 320u * 184u);
    CHECK(pic.y[0] == (uint8_t) 1000 && pic.u[0] == 0x40 && pic.v[0] == 0xC0 && !pic.matches && pic.hash != 0);
    CHECK(!fs::exists(marker));   // the test ended cleanly
    // playback refuses this run's decoder (it was made for the test)
    CHECK(b.open(100, 40, 1920, 1080, nullptr, 0, why) < 0 && b.status().lastReason == Reason::Disabled);
    b.shutdown();
    CHECK(fake::st.deleted == 1 && fake::st.released == 1);

    // a stage that fails ends the test with the reason; the crash guard's file is not left behind
    Broker &c = fake::fresh();
    c.setMarkerPath(marker);
    fake::st.failFrom = 2;   // the decoder's GPU memory
    CHECK(c.testBegin(PLAYBACK_SHAPE, 1, why));
    for (int i = 0; i < 4; i++) {
        r = c.testStep(pic);
    }
    CHECK(r.stage == 4 && !r.ok && r.finished && r.text.find("memory") == 0 && fake::st.queues == 0);
    CHECK(!fs::exists(marker) || c.status().lastReason != Reason::None);
    c.resetForTests();
    fake::releaseAll();
    fs::removeFile(marker);
}

TEST(hwdec_extended_depth_changes_only_the_extended_mode) {
    Traits t;
    t.valid = true;
    t.profile = 100;
    t.level = 40;
    t.codedWidth = t.width = 1920;
    t.codedHeight = 1088;
    t.height = 1080;
    for (int refs = 1; refs <= 8; refs++) {
        for (int buffering: {-1, 4, 8}) {
            for (unsigned depth: {0u, 1u, 2u, 3u, 4u, 5u, 1000u}) {
                t.maxRefFrames = refs;
                t.maxDecBuffering = buffering;
                Plan p = plan(t, true, depth);
                CHECK(p.ok());
                if (refs <= 4) {   // the console-tested set-up, whatever the depth says
                    CHECK(!p.extended && p.pipeline == 4 && p.dpb == 4 && p.outputs == 8);
                    continue;
                }
                const unsigned used = depth < 1 ? 1 : depth > 4 ? 4 : depth;
                CHECK(p.extended && p.pipeline == used && p.dpb >= refs && p.dpb <= EXTENDED_MAX_DPB);
                // every picture held back for reordering, those in flight and two spare
                CHECK(p.outputs >= p.dpb + (int) used + 2 && p.outputs >= 8 && p.outputs <= MAX_OUTPUTS);
                CHECK(4 + p.outputs + (int) used + 1 <= 24);   // platform.c's direct memory blocks
            }
            CHECK(!plan(t, false, 4).ok() || refs <= 4);
        }
    }
    Plan one = plan(t, true);   // the default is the tested depth
    CHECK(one.pipeline == 1 && one.dpb == 8 && one.outputs == 11);
}

TEST(hwdec_depth_needs_this_consoles_own_proof) {
    DepthRecord r;
    r.version = DEPTH_TEST_VERSION;
    r.firmware = "13.02";
    r.pictures = 480;
    r.references = 8;
    r.proven = 4;
    CHECK(provenDepth(r, "13.02", false) == 4);
    DepthRecord back = DepthRecord::parse(r.text());
    CHECK(back.version == r.version && back.firmware == r.firmware && back.neo == r.neo && back.pictures == 480
          && back.references == 8 && back.proven == 4 && provenDepth(back, "13.02", false) == 4);
    // another firmware, console model or decoder version, or too small a test: depth 1
    CHECK(provenDepth(r, "13.04", false) == 1 && provenDepth(r, "", false) == 1 && provenDepth(r, "13.02", true) == 1);
    auto changed = [&r](auto f) {
        DepthRecord c = r;
        f(c);
        return provenDepth(c, "13.02", false);
    };
    CHECK(changed([](DepthRecord &c) { c.version--; }) == 1 && changed([](DepthRecord &c) { c.pictures = 199; }) == 1);
    CHECK(changed([](DepthRecord &c) { c.references = 4; }) == 1);
    for (unsigned depth: {0u, 5u, 4000000000u}) {
        CHECK(changed([depth](DepthRecord &c) { c.proven = depth; }) == 1);
    }
    CHECK(changed([](DepthRecord &c) { c.proven = 2; }) == 2);
    // damaged or foreign files are no record
    const std::string good = r.text();
    for (const std::string &bad: {std::string(), std::string("depth=4"), good + "x", good.substr(0, good.size() - 4),
                                  good.substr(1), std::string("v7-decoder-depth version=1 firmware= neo=0 pictures=480 references=8 proven=4"),
                                  std::string(5000, '1'), std::string("\0\0\0", 3) + good}) {
        CHECK(provenDepth(DepthRecord::parse(bad), "13.02", false) == 1);
    }
    for (size_t i = 0; i + 1 < good.size(); i++) {   // one changed character is never more than the real result
        std::string flipped = good;
        flipped[i] = '#';
        CHECK(provenDepth(DepthRecord::parse(flipped), "13.02", false) == 1);
    }
}

TEST(hwdec_speed_watch_needs_clear_and_lasting_proof) {
    // (picture ms, frames per second, pictures so far, drops so far, sound/picture distance) every 0.25 s
    auto run = [](double pictureMs, double fps, int checks, bool drops, double avSync, int calmEvery = 0) {
        SpeedWatch w;
        for (int i = 0; i < checks; i++) {
            const bool calm = calmEvery > 0 && i % calmEvery == 0;
            if (w.check(calm ? 5 : pictureMs, fps, 100 + (uint64_t) i * 6, drops ? i : 3, avSync)) {
                return i;
            }
        }
        return -1;
    };
    const double nan = std::nan("");
    // the console's own numbers: 40 Mbit/s at depth 1 takes 70.6 ms of 41.7, Sintel about 30 ms
    CHECK(run(72.3, 24, 40, true, nan) == SpeedWatch::CHECKS - 1);
    CHECK(run(72.3, 24, 40, false, 1.5) == SpeedWatch::CHECKS - 1);   // no drops, but sound and picture drift apart
    CHECK(run(31, 24, 400, true, 2) == -1);                           // it keeps up: something else drops frames
    CHECK(run(2.4, 50, 400, true, 0.02) == -1);                       // the standard mode at depth 4
    CHECK(run(72.3, 24, 400, false, 0.02) == -1);                     // slow on paper, but nobody is affected
    CHECK(run(72.3, 24, 400, false, nan) == -1);
    CHECK(run(72.3, 24, 400, true, nan, 3) == -1);                    // a busy scene now and then
    CHECK(run(72.3, 0, 400, true, nan) == -1 && run(0, 24, 400, true, nan) == -1);   // unknown
    SpeedWatch w;   // a start with few pictures says nothing, and it answers once
    for (int i = 0; i < 100; i++) {
        CHECK(!w.check(200, 25, SpeedWatch::FIRST_PICTURES - 1, i, 9));
    }
    int answers = 0;
    for (int i = 0; i < 100; i++) {
        answers += w.check(200, 25, 500, i, 9);
    }
    CHECK(answers == 1);
    w.reset();
    for (int i = 0; i < SpeedWatch::CHECKS - 1; i++) {
        CHECK(!w.check(200, 25, 500, i, 9));
    }
    CHECK(w.check(200, 25, 500, 100, 9));
}

TEST(hwdec_delivery_window_rejects_seek_reset_and_distinguishes_bursts) {
    DeliveryWatch watch;
    for (int i = 0; i < 16; ++i) {
        CHECK(!watch.sample(i * 0.25, 20 + i / 3, 50));
    }
    auto sustained = watch.sample(4, 25, 50);
    CHECK(sustained && sustained->affectedSamples == 5 && std::abs(sustained->loss - 0.025) < 0.00001);
    CHECK(!watch.sample(30, 40, 50));   // seek
    CHECK(!watch.sample(30.25, 0, 50)); // decoder changed; counter reset
    for (int i = 1; i < 16; ++i) {
        CHECK(!watch.sample(30.25 + i * 0.25, 8, 50));
    }
    auto burst = watch.sample(34.25, 8, 50);
    CHECK(burst && burst->affectedSamples == 1 && std::abs(burst->loss - 0.04) < 0.00001);
    CHECK(!watch.sample(35, 8, std::nan("")));
    CHECK(!watch.sample(100, 8, 50));
}

// NG19-FIX1: the extended mode only at depth MIN_EXTENDED_DEPTH or more (below it software is faster); the standard
// mode never depends on it
TEST(hwdec_extended_floor_and_proof_references) {
    CHECK(MIN_EXTENDED_DEPTH == 3);
    Traits t;
    t.valid = true;
    t.profile = 100;
    t.level = 40;
    t.codedWidth = t.width = 1920;
    t.codedHeight = 1088;
    t.height = 1080;
    for (int refs = 1; refs <= 8; refs++) {
        t.maxRefFrames = refs;
        t.maxDecBuffering = -1;
        for (unsigned depth = 1; depth <= 4; depth++) {
            const Plan p = plan(t, true, depth, MIN_EXTENDED_DEPTH);
            if (refs <= 4) {
                CHECK(p.ok() && !p.extended && p.pipeline == 4);
            } else if (depth < MIN_EXTENDED_DEPTH) {
                CHECK(p.reason == Reason::ExtendedSlow && streamRulesOut(p.reason));
                CHECK(p.detail.find("below 3") != std::string::npos);
            } else {
                CHECK(p.ok() && p.extended && p.pipeline == depth);
            }
            CHECK(plan(t, true, depth, 1).ok());   // Validation's depth steps: every depth
        }
    }
    // level 5.0 with 4 references (40 Mbit/s) is extended too: refused below the floor
    t.maxRefFrames = 4;
    t.level = 50;
    CHECK(plan(t, true, 2, MIN_EXTENDED_DEPTH).reason == Reason::ExtendedSlow);
    CHECK(plan(t, true, 4, MIN_EXTENDED_DEPTH).ok());
    CHECK(std::string(reasonKey(Reason::ExtendedSlow)) == "hwdec.reason.extended_slow");
    // the proven depth only for streams that need no more pictures than the proof had
    t.maxRefFrames = 8;
    CHECK(depthFor(t, 4, 8) == 4 && depthFor(t, 4, 6) == 1 && depthFor(t, 4, 0) == 1);
    t.maxRefFrames = 5;
    t.maxDecBuffering = 7;
    CHECK(depthFor(t, 4, 6) == 1 && depthFor(t, 4, 7) == 4);
    t.maxDecBuffering = -1;
    CHECK(depthFor(t, 3, 6) == 3);
    // software is expected for what the stream is, never for faults or the run's state
    for (Reason r: {Reason::Profile, Reason::BitDepth, Reason::Chroma, Reason::Interlaced, Reason::TooLarge,
                    Reason::Level, Reason::Codec, Reason::References, Reason::Crop, Reason::Colour}) {
        CHECK(streamRulesOut(r));
    }
    for (Reason r: {Reason::None, Reason::SettingOff, Reason::MemoryFailed, Reason::CreateFailed, Reason::Busy,
                    Reason::Disabled, Reason::DecodeError, Reason::Timeout, Reason::CopyFailed, Reason::StreamFault,
                    Reason::TooSlow, Reason::NoSps, Reason::ModuleUnavailable, Reason::ComputeQueueFailed}) {
        CHECK(!streamRulesOut(r));
    }
}

TEST(hwdec_depth_record_references) {
    DepthRecord r;
    r.version = DEPTH_TEST_VERSION;
    r.firmware = "13.02";
    r.pictures = 360;
    r.references = 6;   // the 8-reference file did not fit beside the GPU side at this depth
    r.proven = 4;
    CHECK(provenDepth(r, "13.02", false) == 4 && provenReferences(r, "13.02", false) == 6);
    CHECK(provenReferences(DepthRecord::parse(r.text()), "13.02", false) == 6);
    CHECK(provenReferences(r, "13.04", false) == 0 && provenReferences(DepthRecord(), "13.02", false) == 0);
}

// NG19-FIX1: the SAMI step's text check (bench/subtitle_text_check.h)
TEST(validation_subtitle_text_check) {
    const std::vector<std::string> &cues = bench::samiCues();
    CHECK(cues.size() == 4 && cues[0] == "\xC5\x9Eimdi de\xC4\x9Fil, \xC4\xB0stanbul'a gidiyoruz.");
    bench::TextCheck all = bench::checkTexts({cues[0], "", cues[1], cues[0], "\xC2\xA0", cues[2], " ", cues[3]}, cues);
    CHECK(all.matched == 4 && all.other == 0 && all.firstOther.empty());
    // Windows-1254 read as Latin-1 (the mojibake an unconverted file gives): another text, never a match
    bench::TextCheck latin = bench::checkTexts({"\xC3\x9Eimdi de\xC3\xB0il, \xC3\x9Dstanbul'a gidiyoruz.", cues[1]}, cues);
    CHECK(latin.matched == 1 && latin.other == 1 && latin.firstOther.find("imdi") != std::string::npos);
    CHECK(bench::checkTexts({}, cues).matched == 0);
    CHECK(bench::checkTexts({cues[0] + " "}, cues).other == 1);   // exact lines only
}
