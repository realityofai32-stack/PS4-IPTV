#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

#include "image_decode.h"
// declarations only: the implementation is compiled into libcross2d (and into the host test binary)
#include "cross2d/skeleton/stb_image.h"
// NG28: still WebP (libwebp 1.6.0's decoder, third_party/libwebp: BSD-3-Clause)
#include "src/webp/decode.h"

namespace images {

    namespace {
        std::mutex g_stbMutex;

        bool has(const std::string &b, size_t at, const char *sig, size_t n) {
            return b.size() >= at + n && memcmp(b.data() + at, sig, n) == 0;
        }
    }

    namespace {
        const char *webpStatus(VP8StatusCode c) {
            switch (c) {
                case VP8_STATUS_OUT_OF_MEMORY: return "out of memory";
                case VP8_STATUS_INVALID_PARAM: return "invalid parameter";
                case VP8_STATUS_BITSTREAM_ERROR: return "bitstream error";
                case VP8_STATUS_UNSUPPORTED_FEATURE: return "unsupported feature";
                case VP8_STATUS_SUSPENDED: return "suspended";
                case VP8_STATUS_USER_ABORT: return "aborted";
                case VP8_STATUS_NOT_ENOUGH_DATA: return "not enough data";
                default: return "error";
            }
        }

        // NG28: a still WebP (lossy, lossless, with or without alpha) into straight RGBA. The size comes from the
        // header first: nothing is allocated for an image above the limit. The pixels are decoded straight into
        // out.rgba (no second buffer). libwebp keeps no global error state, so decodes run in parallel (no lock);
        // its one-time set-up of the SIMD functions is guarded inside the library (WEBP_USE_THREAD).
        bool decodeWebp(const std::string &bytes, Image &out, std::string *error, int maxDimension) {
            const auto *data = (const uint8_t *) bytes.data();
            WebPBitstreamFeatures features;
            const VP8StatusCode st = WebPGetFeatures(data, bytes.size(), &features);
            if (st != VP8_STATUS_OK) {
                if (error) {
                    *error = std::string("image header: WebP ") + webpStatus(st);
                }
                return false;
            }
            if (features.has_animation) {
                if (error) {
                    *error = "unsupported image format: animated WebP";
                }
                return false;
            }
            const int limit = std::min(maxDimension, MAX_DIMENSION);
            const int w = features.width, h = features.height;
            if (w <= 0 || h <= 0 || w > limit || h > limit) {
                if (error) {
                    *error = "image dimensions out of range: " + std::to_string(w) + "x" + std::to_string(h);
                }
                return false;
            }
            std::vector<uint8_t> px((size_t) w * (size_t) h * 4);
            if (WebPDecodeRGBAInto(data, bytes.size(), px.data(), px.size(), w * 4) == nullptr) {
                if (error) {
                    *error = "image decode: WebP data is damaged or incomplete";
                }
                return false;
            }
            out.w = w;
            out.h = h;
            out.rgba.swap(px);
            return true;
        }
    }

    Format sniff(const std::string &b) {
        if (has(b, 0, "\x89PNG\r\n\x1a\n", 8)) {
            return Format::Png;
        }
        if (has(b, 0, "\xFF\xD8\xFF", 3)) {
            return Format::Jpeg;
        }
        if (has(b, 0, "GIF87a", 6) || has(b, 0, "GIF89a", 6)) {
            return Format::Gif;
        }
        if (has(b, 0, "RIFF", 4) && has(b, 8, "WEBP", 4)) {
            return Format::Webp;
        }
        if (has(b, 0, "BM", 2) && b.size() > 54) {
            return Format::Bmp;
        }
        return Format::Unknown;
    }

    bool decodable(Format f) {
        return f == Format::Png || f == Format::Jpeg || f == Format::Gif || f == Format::Bmp || f == Format::Webp;
    }

    const char *formatName(Format f) {
        switch (f) {
            case Format::Png:
                return "PNG";
            case Format::Jpeg:
                return "JPEG";
            case Format::Gif:
                return "GIF";
            case Format::Bmp:
                return "BMP";
            case Format::Webp:
                return "WebP";
            default:
                return "unknown";
        }
    }

    bool acceptableContentType(const std::string &contentType) {
        std::string ct;
        for (char c: contentType) {
            if (c == ';') {
                break;
            }
            if (c != ' ' && c != '\t') {
                ct += (char) ((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
            }
        }
        if (ct.empty() || ct == "application/octet-stream" || ct == "binary/octet-stream") {
            return true;
        }
        return ct.compare(0, 6, "image/") == 0 && ct != "image/svg+xml";
    }

    bool decode(const std::string &bytes, Image &out, std::string *error, int maxDimension) {
        out = Image();
        Format f = sniff(bytes);
        if (!decodable(f)) {
            if (error) {
                *error = std::string("unsupported image format: ") + formatName(f);
            }
            return false;
        }
        if (bytes.size() > (size_t) 0x7FFFFFFF) {
            if (error) {
                *error = "image too large";
            }
            return false;
        }
        if (f == Format::Webp) {
            return decodeWebp(bytes, out, error, maxDimension);
        }
        std::lock_guard<std::mutex> lock(g_stbMutex);
        const auto *data = (const stbi_uc *) bytes.data();
        int len = (int) bytes.size();
        int w = 0;
        int h = 0;
        int comp = 0;
        if (!stbi_info_from_memory(data, len, &w, &h, &comp)) {
            if (error) {
                *error = std::string("image header: ") + (stbi_failure_reason() ? stbi_failure_reason() : "?");
            }
            return false;
        }
        const int limit = std::min(maxDimension, MAX_DIMENSION);
        if (w <= 0 || h <= 0 || w > limit || h > limit) {
            if (error) {
                *error = "image dimensions out of range: " + std::to_string(w) + "x" + std::to_string(h);
            }
            return false;
        }
        stbi_uc *px = stbi_load_from_memory(data, len, &w, &h, &comp, 4);
        if (px == nullptr) {
            if (error) {
                *error = std::string("image decode: ") + (stbi_failure_reason() ? stbi_failure_reason() : "?");
            }
            return false;
        }
        out.w = w;
        out.h = h;
        out.rgba.assign(px, px + (size_t) w * (size_t) h * 4);
        stbi_image_free(px);
        return true;
    }

    Size fitInside(int srcW, int srcH, int boxW, int boxH, bool allowUpscale) {
        Size s;
        if (srcW <= 0 || srcH <= 0 || boxW <= 0 || boxH <= 0) {
            return s;
        }
        if (!allowUpscale && srcW <= boxW && srcH <= boxH) {
            s.w = srcW;
            s.h = srcH;
            return s;
        }
        double scale = std::min((double) boxW / srcW, (double) boxH / srcH);
        s.w = std::max(1, std::min(boxW, (int) std::lround(srcW * scale)));
        s.h = std::max(1, std::min(boxH, (int) std::lround(srcH * scale)));
        return s;
    }

    Image resizeArea(const Image &src, int w, int h) {
        Image out;
        if (!src.valid() || w <= 0 || h <= 0) {
            return out;
        }
        if (w == src.w && h == src.h) {
            return src;
        }
        out.w = w;
        out.h = h;
        out.rgba.assign((size_t) w * (size_t) h * 4, 0);
        const double sx = (double) src.w / w;
        const double sy = (double) src.h / h;
        for (int dy = 0; dy < h; dy++) {
            double y0 = dy * sy;
            double y1 = std::min((double) src.h, (dy + 1) * sy);
            for (int dx = 0; dx < w; dx++) {
                double x0 = dx * sx;
                double x1 = std::min((double) src.w, (dx + 1) * sx);
                double sum[4] = {0, 0, 0, 0};   // premultiplied r g b, then alpha
                double weight = 0;
                for (int y = (int) y0; y < (int) std::ceil(y1); y++) {
                    double wy = std::min((double) y + 1, y1) - std::max((double) y, y0);
                    if (wy <= 0) {
                        continue;
                    }
                    const uint8_t *row = &src.rgba[(size_t) y * (size_t) src.w * 4];
                    for (int x = (int) x0; x < (int) std::ceil(x1); x++) {
                        double wx = std::min((double) x + 1, x1) - std::max((double) x, x0);
                        if (wx <= 0) {
                            continue;
                        }
                        double wgt = wx * wy;
                        const uint8_t *p = row + (size_t) x * 4;
                        double a = p[3] * wgt;
                        sum[0] += p[0] * a;
                        sum[1] += p[1] * a;
                        sum[2] += p[2] * a;
                        sum[3] += a;
                        weight += wgt;
                    }
                }
                uint8_t *o = &out.rgba[((size_t) dy * (size_t) w + (size_t) dx) * 4];
                if (weight <= 0 || sum[3] <= 0) {
                    continue;   // fully transparent
                }
                for (int c = 0; c < 3; c++) {
                    o[c] = (uint8_t) std::min(255.0, std::round(sum[c] / sum[3]));
                }
                o[3] = (uint8_t) std::min(255.0, std::round(sum[3] / weight));
            }
        }
        return out;
    }

    Image prepare(const Image &src, int boxW, int boxH) {
        Size s = fitInside(src.w, src.h, boxW, boxH, false);
        return resizeArea(src, s.w, s.h);
    }

    EdgeColors edgeColors(const Image &img) {
        EdgeColors out;
        if (!img.valid()) {
            return out;
        }
        constexpr int N = EdgeColors::PARTS;
        // a rectangle's mean, at most about 24 x 24 points of it
        auto mean = [&img](int x0, int y0, int x1, int y1) {
            x1 = std::min(img.w, std::max(x0 + 1, x1));
            y1 = std::min(img.h, std::max(y0 + 1, y1));
            x0 = std::min(x0, x1 - 1);
            y0 = std::min(y0, y1 - 1);
            const int stepX = std::max(1, (x1 - x0) / 24), stepY = std::max(1, (y1 - y0) / 24);
            double sum[3] = {0, 0, 0}, weight = 0;
            for (int y = y0; y < y1; y += stepY) {
                for (int x = x0; x < x1; x += stepX) {
                    const uint8_t *p = &img.rgba[((size_t) y * (size_t) img.w + (size_t) x) * 4];
                    for (int c = 0; c < 3; c++) {
                        sum[c] += (double) p[c] * p[3];
                    }
                    weight += p[3];
                }
            }
            Average a;
            if (weight > 0) {
                a.r = (float) (sum[0] / weight);
                a.g = (float) (sum[1] / weight);
                a.b = (float) (sum[2] / weight);
            }
            return a;
        };
        const int dx = std::max(1, img.w * 8 / 100), dy = std::max(1, img.h * 8 / 100);
        for (int i = 0; i < N; i++) {
            const int xa = (int) ((long) img.w * i / N), xb = (int) ((long) img.w * (i + 1) / N);
            const int ya = (int) ((long) img.h * i / N), yb = (int) ((long) img.h * (i + 1) / N);
            out.top[i] = mean(xa, 0, xb, dy);
            out.bottom[i] = mean(xa, img.h - dy, xb, img.h);
            out.left[i] = mean(0, ya, dx, yb);
            out.right[i] = mean(img.w - dx, ya, img.w, yb);
        }
        return out;
    }

    Average averageColor(const Image &img) {
        Average out;
        if (!img.valid()) {
            return out;
        }
        const int stepX = std::max(1, img.w / 64);
        const int stepY = std::max(1, img.h / 64);
        double sum[3] = {0, 0, 0};
        double weight = 0;
        for (int y = stepY / 2; y < img.h; y += stepY) {
            const uint8_t *row = &img.rgba[(size_t) y * (size_t) img.w * 4];
            for (int x = stepX / 2; x < img.w; x += stepX) {
                const uint8_t *p = row + (size_t) x * 4;
                double a = p[3];
                sum[0] += p[0] * a;
                sum[1] += p[1] * a;
                sum[2] += p[2] * a;
                weight += a;
            }
        }
        if (weight > 0) {
            out.r = (float) (sum[0] / weight);
            out.g = (float) (sum[1] / weight);
            out.b = (float) (sum[2] / weight);
        }
        return out;
    }
}
