// Image format sniffing, decoding and downscaling (host-testable).
//
// Decoding uses stb_image, the decoder libcross2d compiles in (gl_texture.cpp; 1.0.0: v2.34 from third_party/stb
// in place of libcross2d's v2.23, README.V7.txt there): PNG (incl.
// palette/tRNS), JPEG (baseline/progressive), GIF (first frame), BMP; and since NG28 libwebp 1.6.0's decoder
// (third_party/libwebp) for still WebP (lossy, lossless, alpha; an animated WebP is refused as such).
// Dimensions are checked from the header before the full decode, so a huge image is rejected without
// allocating for it. stb_image keeps its failure reason in a global, so its decodes are serialized; WebP
// decodes are not (libwebp has no global state).

#ifndef PS4IPTV_IMAGES_IMAGE_DECODE_H
#define PS4IPTV_IMAGES_IMAGE_DECODE_H

#include <cstdint>
#include <string>
#include <vector>

namespace images {

    enum class Format {
        Unknown,
        Png,
        Jpeg,
        Gif,
        Bmp,
        Webp      // NG28: still images decoded (libwebp); animated ones refused
    };

    Format sniff(const std::string &bytes);

    bool decodable(Format f);

    const char *formatName(Format f);

    // HTTP Content-Type values worth decoding (the bytes are sniffed regardless): image/*, a generic
    // binary type, or none at all. Rejects e.g. text/html error pages.
    bool acceptableContentType(const std::string &contentType);

    struct Image {
        int w = 0;
        int h = 0;
        std::vector<uint8_t> rgba;   // straight (non-premultiplied) alpha, rows of w*4 bytes

        bool valid() const { return w > 0 && h > 0 && rgba.size() == (size_t) w * (size_t) h * 4; }
    };

    const int MAX_DIMENSION = 4096;

    // maxDimension: larger images are rejected from their header, before any pixel is allocated
    bool decode(const std::string &bytes, Image &out, std::string *error = nullptr, int maxDimension = MAX_DIMENSION);

    struct Size {
        int w = 0;
        int h = 0;
    };

    // largest size with the source aspect ratio that fits in the box (at least 1x1);
    // without allowUpscale the source size is kept when it already fits
    Size fitInside(int srcW, int srcH, int boxW, int boxH, bool allowUpscale);

    // area-average resample to w x h (for shrinking). Colour is averaged with alpha weighting, so
    // transparent pixels never darken the edges of a logo.
    Image resizeArea(const Image &src, int w, int h);

    // fit into the box without upscaling (the GPU scales small images up)
    Image prepare(const Image &src, int boxW, int boxH);

    struct Average {
        float r = 0;
        float g = 0;
        float b = 0;
    };

    // alpha-weighted mean colour, sampled on a grid of at most 64 x 64 points (cheap at any size); black when the
    // image is empty or fully transparent
    Average averageColor(const Image &img);

    // the colours along the image's four edges: PARTS pieces per side, each the alpha-weighted mean of a strip 8 % of
    // the image deep (left / right from the top, top / bottom from the left). Black when empty.
    struct EdgeColors {
        static constexpr int PARTS = 12;
        Average top[PARTS], bottom[PARTS], left[PARTS], right[PARTS];
    };

    EdgeColors edgeColors(const Image &img);
}

#endif // PS4IPTV_IMAGES_IMAGE_DECODE_H
