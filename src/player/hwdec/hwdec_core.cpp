#include <algorithm>
#include <climits>
#include <cstring>
#include <limits>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

#include "hwdec_core.h"

namespace hwdec {

    const char *reasonText(Reason r) {
        switch (r) {
            case Reason::None: return "none";
            case Reason::SettingOff: return "the setting is off";
            case Reason::NotInThisBuild: return "not in this build";
            case Reason::ModuleUnavailable: return "libSceVideodec2 not loaded";
            case Reason::SymbolsMissing: return "a libSceVideodec2 function is missing";
            case Reason::ComputeQueueFailed: return "compute queue refused";
            case Reason::MemoryFailed: return "decoder memory not allocated";
            case Reason::CreateFailed: return "decoder refused";
            case Reason::Busy: return "decoder busy with another stream";
            case Reason::Disabled: return "disabled after a fault in this run";
            case Reason::Profile: return "profile not Baseline / Main / High";
            case Reason::BitDepth: return "more than 8 bits";
            case Reason::Chroma: return "not 4:2:0";
            case Reason::Interlaced: return "interlaced (field / MBAFF) coding";
            case Reason::TooLarge: return "larger than 1920x1088";
            case Reason::Level: return "level above 5.1";
            case Reason::AuTooLarge: return "access unit too large";
            case Reason::DecodeError: return "decoder error";
            case Reason::Timeout: return "decoder call timed out";
            case Reason::CopyFailed: return "unexpected picture layout";
            case Reason::Codec: return "not H.264";
            case Reason::References: return "too many reference frames";
            case Reason::LevelMode: return "level 5.0 / 5.1 needs the extended mode";
            case Reason::ReferencesMode: return "more than 4 reference frames need the extended mode";
            case Reason::FrameRate: return "more than 30 pictures a second in the extended mode";
            case Reason::Crop: return "cropped at the left, top or right edge";
            case Reason::Colour: return "full range or not BT.709";
            case Reason::NoSps: return "no readable sequence parameter set";
            case Reason::StreamFault: return "stopped for this stream after an error";
            case Reason::TooSlow: return "too slow for this video";
            case Reason::ExtendedSlow: return "the extended mode would be too slow at the depth this console allows";
        }
        return "unknown";
    }

    bool streamRulesOut(Reason r) {
        switch (r) {
            case Reason::Profile:
            case Reason::BitDepth:
            case Reason::Chroma:
            case Reason::Interlaced:
            case Reason::TooLarge:
            case Reason::Level:
            case Reason::Codec:
            case Reason::References:
            case Reason::LevelMode:
            case Reason::ReferencesMode:
            case Reason::FrameRate:
            case Reason::Crop:
            case Reason::Colour:
            case Reason::ExtendedSlow:
                return true;
            default:
                return false;
        }
    }

    const char *reasonKey(Reason r) {
        switch (r) {
            case Reason::None: return "hwdec.reason.none";
            case Reason::SettingOff: return "hwdec.reason.off";
            case Reason::NotInThisBuild: return "hwdec.reason.not_built";
            case Reason::ModuleUnavailable:
            case Reason::SymbolsMissing:
                return "hwdec.reason.unavailable";
            case Reason::MemoryFailed: return "hwdec.reason.memory";
            case Reason::ComputeQueueFailed:
            case Reason::CreateFailed:
                return "hwdec.reason.init_failed";
            case Reason::Busy: return "hwdec.reason.busy";
            case Reason::Disabled: return "hwdec.reason.disabled";
            case Reason::Profile: return "hwdec.reason.profile";
            case Reason::BitDepth: return "hwdec.reason.bit_depth";
            case Reason::Chroma: return "hwdec.reason.chroma";
            case Reason::Interlaced: return "hwdec.reason.interlaced";
            case Reason::TooLarge: return "hwdec.reason.too_large";
            case Reason::Level: return "hwdec.reason.level";
            case Reason::References: return "hwdec.reason.refs";
            case Reason::LevelMode: return "hwdec.reason.level_mode";
            case Reason::ReferencesMode: return "hwdec.reason.refs_mode";
            case Reason::FrameRate: return "hwdec.reason.frame_rate";
            case Reason::Crop: return "hwdec.reason.crop";
            case Reason::Colour: return "hwdec.reason.colour";
            case Reason::NoSps: return "hwdec.reason.no_sps";
            case Reason::StreamFault: return "hwdec.reason.stream_fault";
            case Reason::TooSlow: return "hwdec.reason.too_slow";
            case Reason::ExtendedSlow: return "hwdec.reason.extended_slow";
            case Reason::AuTooLarge:
            case Reason::DecodeError:
            case Reason::CopyFailed:
                return "hwdec.reason.error";
            case Reason::Timeout: return "hwdec.reason.timeout";
            case Reason::Codec: return "hwdec.reason.codec";
        }
        return "hwdec.reason.error";
    }

    namespace {

        // RBSP bit reader (emulation prevention bytes removed beforehand)
        class Bits {
        public:
            Bits(const std::vector<uint8_t> &d) : data(d) {}

            bool ok() const { return !overrun; }

            unsigned bit() {
                if (pos >= data.size() * 8) {
                    overrun = true;
                    return 0;
                }
                unsigned b = (data[pos / 8] >> (7 - pos % 8)) & 1u;
                pos++;
                return b;
            }

            unsigned bits(int n) {
                unsigned v = 0;
                for (int i = 0; i < n; i++) {
                    v = (v << 1) | bit();
                }
                return v;
            }

            // ue(v): at most 31 leading zeros (larger values are invalid here)
            unsigned ue() {
                int zeros = 0;
                while (bit() == 0) {
                    if (++zeros > 31 || overrun) {
                        overrun = true;
                        return 0;
                    }
                }
                return zeros == 0 ? 0 : ((1u << zeros) - 1) + bits(zeros);
            }

            int se() {
                unsigned v = ue();
                return (v & 1) ? (int) ((v + 1) / 2) : -(int) (v / 2);
            }

        private:
            const std::vector<uint8_t> &data;
            size_t pos = 0;
            bool overrun = false;
        };

        std::vector<uint8_t> unescape(const uint8_t *p, size_t n) {
            std::vector<uint8_t> out;
            out.reserve(n);
            int zeros = 0;
            for (size_t i = 0; i < n; i++) {
                if (zeros >= 2 && p[i] == 3) {
                    zeros = 0;   // emulation prevention byte
                    continue;
                }
                out.push_back(p[i]);
                zeros = p[i] == 0 ? zeros + 1 : 0;
            }
            return out;
        }

        bool skipScalingList(Bits &b, int size) {
            int last = 8, next = 8;
            for (int j = 0; j < size; j++) {
                if (next != 0) {
                    int delta = b.se();
                    if (delta < -128 || delta > 127) {
                        return false;
                    }
                    next = (last + delta + 256) % 256;
                }
                last = next == 0 ? last : next;
            }
            return b.ok();
        }

        void skipHrd(Bits &b) {
            unsigned count = b.ue();
            b.bits(8);   // bit_rate_scale, cpb_size_scale
            if (count > 31) {
                return;   // invalid: the caller's position check fails or reads plain defaults
            }
            for (unsigned i = 0; i <= count && b.ok(); i++) {
                b.ue();
                b.ue();
                b.bit();
            }
            b.bits(20);   // four 5-bit lengths
        }

        // the VUI part into a copy of the traits: used only when all of it could be read
        bool parseVui(Bits &b, Traits &t) {
            if (b.bit() && b.bits(8) == 255) {   // aspect_ratio_info, Extended_SAR
                b.bits(16);
                b.bits(16);
            }
            if (b.bit()) {
                b.bit();   // overscan_appropriate_flag
            }
            if (b.bit()) {   // video_signal_type_present_flag
                b.bits(3);
                t.fullRange = b.bit() != 0;
                if (b.bit()) {
                    t.primaries = (int) b.bits(8);
                    t.transfer = (int) b.bits(8);
                    t.matrix = (int) b.bits(8);
                }
            }
            if (b.bit()) {   // chroma_loc_info_present_flag
                b.ue();
                b.ue();
            }
            if (b.bit()) {   // timing_info_present_flag
                uint32_t units = b.bits(16) << 16;
                units |= b.bits(16);
                uint32_t scale = b.bits(16) << 16;
                scale |= b.bits(16);
                b.bit();
                if (units > 0 && scale > 0) {
                    t.fps = (double) scale / (2.0 * (double) units);
                }
            }
            bool nal = b.bit() != 0;
            if (nal) {
                skipHrd(b);
            }
            bool vcl = b.bit() != 0;
            if (vcl) {
                skipHrd(b);
            }
            if (nal || vcl) {
                b.bit();   // low_delay_hrd_flag
            }
            b.bit();   // pic_struct_present_flag
            if (b.bit()) {   // bitstream_restriction_flag
                b.bit();
                b.ue();
                b.ue();
                b.ue();
                b.ue();
                b.ue();   // max_num_reorder_frames
                unsigned buffering = b.ue();
                if (buffering > 16) {
                    return false;
                }
                t.maxDecBuffering = (int) buffering;
            }
            return b.ok();
        }

        // the next NAL unit of an Annex B buffer at or after `from`: [begin, end) of its bytes (after the start code)
        bool nextNal(const uint8_t *d, size_t n, size_t &from, size_t &begin, size_t &end) {
            size_t i = from;
            while (i + 3 <= n && !(d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1)) {
                i++;
            }
            if (i + 3 > n) {
                return false;
            }
            begin = i + 3;
            size_t j = begin;
            while (j + 3 <= n && !(d[j] == 0 && d[j + 1] == 0 && (d[j + 2] == 1 || (d[j + 2] == 0 && j + 3 < n && d[j + 3] == 1)))) {
                j++;
            }
            end = j + 3 <= n ? j : n;
            from = end;
            return end > begin;
        }
    }

    int levelDpbFrames(int level, int codedWidth, int codedHeight) {
        static const struct {
            int level;
            long maxDpbMbs;
        } TABLE[] = {{9, 396}, {10, 396}, {11, 900}, {12, 2376}, {13, 2376}, {20, 2376}, {21, 4752}, {22, 8100},
                     {30, 8100}, {31, 18000}, {32, 20480}, {40, 32768}, {41, 32768}, {42, 34816}, {50, 110400},
                     {51, 184320}, {52, 184320}, {60, 696320}, {61, 696320}, {62, 696320}};
        long frameMbs = (long) ((codedWidth + 15) / 16) * (long) ((codedHeight + 15) / 16);
        if (frameMbs <= 0) {
            return 0;
        }
        for (const auto &e: TABLE) {
            if (e.level == level) {
                return (int) std::max(1L, std::min(16L, e.maxDpbMbs / frameMbs));
            }
        }
        return 0;
    }

    uint64_t fnv1a(const uint8_t *data, size_t size, uint64_t hash) {
        for (size_t i = 0; i < size; i++) {
            hash ^= data[i];
            hash *= 0x100000001b3ULL;
        }
        return hash;
    }

    bool parseSps(const uint8_t *nal, size_t size, Traits &out) {
        out = Traits();
        if (nal == nullptr || size < 4 || (nal[0] & 0x1F) != 7) {
            return false;
        }
        std::vector<uint8_t> rbsp = unescape(nal + 1, std::min(size - 1, (size_t) 4096));
        Bits b(rbsp);
        out.profile = (int) b.bits(8);
        b.bits(8);   // constraint flags
        out.level = (int) b.bits(8);
        static const int KNOWN[] = {66, 77, 88, 100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135};
        if (std::find(std::begin(KNOWN), std::end(KNOWN), out.profile) == std::end(KNOWN) || out.level > 62) {
            return false;   // not an H.264 profile / level
        }
        if (b.ue() > 31) {
            return false;   // seq_parameter_set_id
        }
        static const int HIGH[] = {100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135};
        if (std::find(std::begin(HIGH), std::end(HIGH), out.profile) != std::end(HIGH)) {
            unsigned chroma = b.ue();
            if (chroma > 3) {
                return false;
            }
            out.chroma = (int) chroma;
            if (out.chroma == 3) {
                b.bit();   // separate_colour_plane_flag
            }
            // checked before the addition: a huge bit_depth_minus8 overflowed int (fuzz_hwdec, HWDEC-1-DIAG1)
            unsigned lumaMinus8 = b.ue();
            unsigned chromaMinus8 = b.ue();
            if (lumaMinus8 > 6 || chromaMinus8 > 6) {
                return false;
            }
            out.bitDepth = 8 + (int) lumaMinus8;
            int chromaDepth = 8 + (int) chromaMinus8;
            out.bitDepth = std::max(out.bitDepth, chromaDepth);
            b.bit();   // qpprime_y_zero_transform_bypass_flag
            if (b.bit()) {   // seq_scaling_matrix_present_flag
                for (int i = 0; i < (out.chroma != 3 ? 8 : 12); i++) {
                    if (b.bit() && !skipScalingList(b, i < 6 ? 16 : 64)) {
                        return false;
                    }
                }
            }
        }
        if (b.ue() > 12) {
            return false;   // log2_max_frame_num_minus4
        }
        unsigned pocType = b.ue();
        if (pocType == 0) {
            if (b.ue() > 12) {
                return false;
            }
        } else if (pocType == 1) {
            b.bit();
            b.se();
            b.se();
            unsigned cycle = b.ue();
            if (cycle > 255) {
                return false;
            }
            for (unsigned i = 0; i < cycle; i++) {
                b.se();
            }
        } else if (pocType != 2) {
            return false;
        }
        unsigned refs = b.ue();
        if (refs > 32) {
            return false;   // max_num_ref_frames
        }
        out.maxRefFrames = (int) refs;
        b.bit();   // gaps_in_frame_num_value_allowed_flag
        unsigned widthMbs = b.ue() + 1;
        unsigned heightUnits = b.ue() + 1;
        out.progressive = b.bit() != 0;   // frame_mbs_only_flag
        if (!out.progressive) {
            b.bit();   // mb_adaptive_frame_field_flag
        }
        b.bit();   // direct_8x8_inference_flag
        if (widthMbs > 1024 || heightUnits > 1024) {
            return false;
        }
        out.codedWidth = (int) widthMbs * 16;
        out.codedHeight = (int) heightUnits * 16 * (out.progressive ? 1 : 2);
        int cropUnitX = out.chroma == 1 || out.chroma == 2 ? 2 : 1;
        int cropUnitY = (out.chroma == 1 ? 2 : 1) * (out.progressive ? 1 : 2);
        unsigned left = 0, right = 0, top = 0, bottom = 0;
        if (b.bit()) {   // frame_cropping_flag
            left = b.ue();
            right = b.ue();
            top = b.ue();
            bottom = b.ue();
        }
        if (!b.ok()) {
            return false;
        }
        long w = (long) out.codedWidth - (long) cropUnitX * ((long) left + right);
        long h = (long) out.codedHeight - (long) cropUnitY * ((long) top + bottom);
        if (w <= 0 || h <= 0) {
            return false;
        }
        out.width = (int) w;
        out.height = (int) h;
        out.cropLeft = cropUnitX * (int) left;
        out.cropTop = cropUnitY * (int) top;
        out.valid = true;
        Traits withVui = out;
        if (b.bit() && parseVui(b, withVui)) {   // vui_parameters_present_flag
            out = withVui;
        }
        return true;
    }

    bool fromExtradata(const uint8_t *d, size_t n, Traits &out) {
        out = Traits();
        if (d == nullptr || n < 7) {
            return false;
        }
        if (d[0] == 1) {
            // avcC: version, profile, compatibility, level, length size, SPS count, then [u16 size, NAL]...
            size_t at = 6;
            int count = d[5] & 0x1F;
            for (int i = 0; i < count && at + 2 <= n; i++) {
                size_t len = ((size_t) d[at] << 8) | d[at + 1];
                at += 2;
                if (at + len > n) {
                    return false;
                }
                if (parseSps(d + at, len, out)) {
                    return true;
                }
                at += len;
            }
            return false;
        }
        AuInfo info = inspect(d, n);
        out = info.traits;
        return info.sps && out.valid;
    }

    AuInfo inspect(const uint8_t *au, size_t size) {
        AuInfo info;
        if (au == nullptr) {
            return info;
        }
        size_t from = 0, begin = 0, end = 0;
        int guard = 0;
        while (guard++ < 4096 && nextNal(au, size, from, begin, end)) {
            int type = au[begin] & 0x1F;
            if (type == 5) {
                info.idr = true;
                info.slice = true;
            } else if (type == 1) {
                info.slice = true;
            } else if (type == 7 && !info.sps) {
                Traits t;
                if (parseSps(au + begin, end - begin, t)) {
                    info.sps = true;
                    info.traits = t;
                }
            }
        }
        return info;
    }

    Reason check(const Traits &t) {
        if (!t.valid) {
            return Reason::None;   // nothing known yet: the parameter sets inside the stream decide
        }
        if (t.profile != 66 && t.profile != 77 && t.profile != 100) {
            return Reason::Profile;
        }
        if (t.chroma != 1) {
            return Reason::Chroma;
        }
        if (t.bitDepth != 8) {
            return Reason::BitDepth;
        }
        if (!t.progressive) {
            return Reason::Interlaced;
        }
        if (t.codedWidth > MAX_WIDTH || t.codedHeight > MAX_HEIGHT) {
            return Reason::TooLarge;
        }
        if (t.level > MAX_LEVEL) {
            return Reason::Level;
        }
        return Reason::None;
    }

    Plan plan(const Traits &t, bool allowExtended, unsigned extendedDepth, unsigned minDepth) {
        Plan p;
        if (!t.valid) {
            return p;
        }
        p.detail = std::to_string(t.maxRefFrames) + " reference frames, level " + std::to_string(t.level / 10) + "."
                   + std::to_string(t.level % 10) + ", profile " + std::to_string(t.profile) + ", "
                   + std::to_string(t.width) + "x" + std::to_string(t.height);
        p.reason = check(t);
        if (!p.ok()) {
            return p;
        }
        if (t.cropLeft != 0 || t.cropTop != 0 || t.width != t.codedWidth) {
            p.reason = Reason::Crop;
            return p;
        }
        if (t.fullRange || !colourOk(t.primaries) || !colourOk(t.transfer) || !colourOk(t.matrix)) {
            p.reason = Reason::Colour;
            return p;
        }
        if (t.maxRefFrames < 1 || t.maxRefFrames > EXTENDED_MAX_DPB) {
            p.reason = Reason::References;
            return p;
        }
        if (t.maxRefFrames <= 4 && t.level <= 42) {
            return p;   // the console-tested set-up, whatever the extended setting says
        }
        // a stream may hold back more pictures for reordering than it references
        int need = std::max(4, std::max(t.maxRefFrames, t.maxDecBuffering));
        if (need > EXTENDED_MAX_DPB) {
            p.reason = Reason::References;
        } else if (!allowExtended) {
            p.reason = t.maxRefFrames > 4 ? Reason::ReferencesMode : Reason::LevelMode;
        } else if (t.fps > 30.5) {
            p.reason = Reason::FrameRate;
        } else {
            p.extended = true;
            p.pipeline = std::min(MAX_DEPTH, std::max(1u, extendedDepth));
            if (p.pipeline < minDepth) {
                p.reason = Reason::ExtendedSlow;
                p.detail += ", depth " + std::to_string(p.pipeline) + " below " + std::to_string(minDepth);
                return p;
            }
            p.dpb = need;
            p.outputs = std::min(MAX_OUTPUTS, std::max(8, need + (int) p.pipeline + 2));
        }
        return p;
    }

    unsigned depthFor(const Traits &t, unsigned provenDepth, int provenReferences) {
        const int need = std::max(t.maxRefFrames, t.maxDecBuffering);
        return need <= provenReferences ? provenDepth : 1;
    }

    void PtsQueue::push(int64_t pts) {
        if (pts == INT64_MIN) {
            return;
        }
        if (items.size() >= MAX) {
            items.erase(std::min_element(items.begin(), items.end()));
        }
        items.push_back(pts);
    }

    int64_t PtsQueue::popSmallest() {
        if (items.empty()) {
            return INT64_MIN;
        }
        auto it = std::min_element(items.begin(), items.end());
        int64_t v = *it;
        items.erase(it);
        return v;
    }

    bool copyNv12(const uint8_t *src, size_t srcBytes, int pitch, int storedHeight, int left, int top, int width,
                  int height, uint8_t *y, int lineY, uint8_t *u, int lineU, uint8_t *v, int lineV) {
        if (src == nullptr || y == nullptr || u == nullptr || v == nullptr || pitch <= 0 || storedHeight <= 0
            || width <= 0 || height <= 0 || left < 0 || top < 0 || (left | top | width | height) & 1
            || left > pitch - width || top > storedHeight - height || lineY < width || lineU < width / 2
            || lineV < width / 2) {
            return false;
        }
        if (static_cast<size_t>(pitch) > std::numeric_limits<size_t>::max() / static_cast<size_t>(storedHeight)) {
            return false;
        }
        size_t lumaBytes = (size_t) pitch * (size_t) storedHeight;
        if (lumaBytes > srcBytes || lumaBytes / 2 > srcBytes - lumaBytes) {
            return false;   // the chroma plane would end outside the picture's memory
        }
        for (int row = 0; row < height; row++) {
            memcpy(y + (size_t) row * (size_t) lineY, src + (size_t) (top + row) * (size_t) pitch + (size_t) left,
                   (size_t) width);
        }
        const uint8_t *chroma = src + lumaBytes;
        int cw = width / 2;
        for (int row = 0; row < height / 2; row++) {
            const uint8_t *s = chroma + (size_t) (top / 2 + row) * (size_t) pitch + (size_t) left;
            uint8_t *du = u + (size_t) row * (size_t) lineU;
            uint8_t *dv = v + (size_t) row * (size_t) lineV;
            int x = 0;
#if defined(__SSE2__)
            const __m128i lowByte = _mm_set1_epi16(255);
            for (; x + 16 <= cw; x += 16) {
                const auto a = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + 2 * x));
                const auto b = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + 2 * x + 16));
                const auto cb = _mm_packus_epi16(_mm_and_si128(a, lowByte), _mm_and_si128(b, lowByte));
                const auto cr = _mm_packus_epi16(_mm_srli_epi16(a, 8), _mm_srli_epi16(b, 8));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(du + x), cb);
                _mm_storeu_si128(reinterpret_cast<__m128i *>(dv + x), cr);
            }
#endif
            for (; x < cw; x++) {
                du[x] = s[2 * x];
                dv[x] = s[2 * x + 1];
            }
        }
        return true;
    }
}
