#include "subtitle_render.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
#include <ass/ass.h>
}

#include "../platform/fs.h"

namespace subrender {

    namespace {
        // FFmpeg 5.0 ff_ass_subtitle_header_default (libavcodec/ass.c), what mpv's converter hands libass; the
        // version comment is left out (libass ignores comments)
        const char HEADER[] =
                "[Script Info]\r\n"
                "ScriptType: v4.00+\r\n"
                "PlayResX: 384\r\n"
                "PlayResY: 288\r\n"
                "ScaledBorderAndShadow: yes\r\n"
                "\r\n"
                "[V4+ Styles]\r\n"
                "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, "
                "Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, "
                "Alignment, MarginL, MarginR, MarginV, Encoding\r\n"
                "Style: Default,Arial,16,&Hffffff,&Hffffff,&H0,&H0,0,0,0,0,100,100,0,0,1,1,0,2,10,10,10,0\r\n"
                "\r\n"
                "[Events]\r\n"
                "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\r\n";

        // "#RRGGBB" / "#AARRGGBB" (mpv m_color) -> RGBA
        uint32_t parseColor(const std::string &v, uint32_t fallback) {
            if (v.size() != 7 && v.size() != 9) {
                return fallback;
            }
            if (v[0] != '#') {
                return fallback;
            }
            char *end = nullptr;
            const unsigned long n = strtoul(v.c_str() + 1, &end, 16);
            if (end == nullptr || *end != 0) {
                return fallback;
            }
            if (v.size() == 7) {
                return ((uint32_t) n << 8) | 0xFFu;
            }
            return ((uint32_t) n << 8) | ((uint32_t) (n >> 24) & 0xFFu);
        }

        // mpv's MP_ASS_COLOR: RGBA -> libass 0xRRGGBB(255 - A)
        uint32_t assColor(uint32_t rgba) {
            return (rgba & 0xFFFFFF00u) | (0xFFu - (rgba & 0xFFu));
        }

        // sub/ass_mp.c mp_ass_set_style, line for line
        void setStyle(ASS_Style *style, double resY, const Options &o) {
            if (!style->FontName || strcmp(style->FontName, o.font.c_str()) != 0) {
                free(style->FontName);
                style->FontName = strdup(o.font.c_str());
            }
            const double scale = resY / 720.0;
            style->FontSize = o.fontSize * scale;
            style->PrimaryColour = assColor(o.color);
            style->SecondaryColour = style->PrimaryColour;
            style->OutlineColour = assColor(o.borderColor);
            if (o.backColor & 0xFFu) {
                style->BackColour = assColor(o.backColor);
                style->BorderStyle = 4;   // opaque box
            } else {
                style->BackColour = assColor(o.shadowColor);
                style->BorderStyle = 1;   // outline
            }
            style->Outline = o.borderSize * scale;
            style->Shadow = o.shadowOffset * scale;
            style->Spacing = o.spacing * scale;
            style->MarginL = (int) (o.marginX * scale);
            style->MarginR = style->MarginL;
            style->MarginV = (int) (o.marginY * scale);
            style->ScaleX = 1.;
            style->ScaleY = 1.;
            style->Alignment = 1 + (o.alignX + 1) + (o.alignY + 2) % 3 * 4;
#ifdef ASS_JUSTIFY_LEFT
            style->Justify = 0;
#endif
            style->Blur = o.blur;
            style->Bold = 0;
            style->Italic = 0;
        }

        // one ASS_Image over the picture (straight alpha, "over")
        void blend(const ASS_Image *img, Picture &p) {
            const uint32_t c = img->color;
            const int r = (int) (c >> 24), g = (int) ((c >> 16) & 0xFF), b = (int) ((c >> 8) & 0xFF);
            const int opacity = 255 - (int) (c & 0xFF);
            for (int y = 0; y < img->h; y++) {
                const uint8_t *src = img->bitmap + (size_t) y * (size_t) img->stride;
                uint8_t *dst = p.rgba.data() + ((size_t) (img->dst_y - p.y + y) * (size_t) p.w + (size_t) (img->dst_x - p.x)) * 4;
                for (int x = 0; x < img->w; x++, dst += 4) {
                    const int a = (src[x] * opacity + 127) / 255;
                    if (a == 0) {
                        continue;
                    }
                    const int da = dst[3];
                    const int outA = a + (da * (255 - a) + 127) / 255;
                    if (outA <= 0) {
                        continue;
                    }
                    const int keep = da * (255 - a) / 255;
                    dst[0] = (uint8_t) ((r * a + dst[0] * keep + outA / 2) / outA);
                    dst[1] = (uint8_t) ((g * a + dst[1] * keep + outA / 2) / outA);
                    dst[2] = (uint8_t) ((b * a + dst[2] * keep + outA / 2) / outA);
                    dst[3] = (uint8_t) outA;
                }
            }
        }
    }

    Options parse(const std::vector<std::pair<std::string, std::string>> &mpvOptions) {
        Options o;
        for (const auto &kv: mpvOptions) {
            const std::string &k = kv.first, &v = kv.second;
            if (k == "sub-font") {
                o.font = v;
            } else if (k == "sub-scale") {
                o.subScale = atof(v.c_str());
            } else if (k == "sub-pos") {
                o.subPos = std::max(0, std::min(150, atoi(v.c_str())));
            } else if (k == "sub-color") {
                o.color = parseColor(v, o.color);
            } else if (k == "sub-border-color") {
                o.borderColor = parseColor(v, o.borderColor);
            } else if (k == "sub-border-size") {
                o.borderSize = atof(v.c_str());
            } else if (k == "sub-blur") {
                o.blur = atof(v.c_str());
            } else if (k == "sub-back-color") {
                o.backColor = parseColor(v, o.backColor);
            } else if (k == "sub-shadow-offset") {
                o.shadowOffset = atof(v.c_str());
            } else if (k == "sub-shadow-color") {
                o.shadowColor = parseColor(v, o.shadowColor);
            }
        }
        return o;
    }

    Renderer::Renderer(const std::string &configDir) : dir(configDir) {
        ASS_Library *lib = ass_library_init();
        if (lib == nullptr) {
            return;
        }
        // mpv: mp_ass_init (the fonts folder into the library), sd_ass assobjects_init (embedded fonts: none here)
        const std::string fonts = fs::join(dir, "fonts");
        if (fs::isDir(fonts)) {
            ass_set_fonts_dir(lib, fonts.c_str());
        }
        ASS_Renderer *r = ass_renderer_init(lib);
        if (r == nullptr) {
            ass_library_done(lib);
            return;
        }
        library = lib;
        renderer = r;
    }

    Renderer::~Renderer() {
        if (renderer != nullptr) {
            ass_renderer_done((ASS_Renderer *) renderer);
        }
        if (library != nullptr) {
            ass_library_done((ASS_Library *) library);
        }
    }

    bool Renderer::render(const substyle::Style &style, const std::string &text, int width, int height, Picture &out) {
        out = Picture();
        if (!ok() || width <= 0 || height <= 0) {
            return false;
        }
        auto *lib = (ASS_Library *) library;
        auto *r = (ASS_Renderer *) renderer;
        const Options o = parse(substyle::mpvOptions(style));
        // mpv: mp_ass_configure_fonts (the default font file, the family, the provider), when the renderer is made;
        // here again when the family changes (mpv makes a new renderer for the next file)
        if (fontsFor != o.font || fontsFor.empty()) {
            std::string font = fs::join(dir, "subfont.ttf");
            std::string conf = fs::join(dir, "fonts.conf");
#ifdef __PS4__
            const ASS_DefaultFontProvider provider = ASS_FONTPROVIDER_AUTODETECT;   // mpv's default (the console has none)
#else
            // the PC preview: the console's libass has no system font provider (no fontconfig), so none here either
            // - only the default font and the fonts folder, as on the console
            const ASS_DefaultFontProvider provider = ASS_FONTPROVIDER_NONE;
#endif
            ass_set_fonts(r, fs::fileSize(font) > 0 ? font.c_str() : nullptr, o.font.c_str(), provider,
                          fs::fileSize(conf) > 0 ? conf.c_str() : nullptr, 1);
            fontsFor = o.font;
        }
        ASS_Track *track = ass_new_track(lib);
        if (track == nullptr) {
            return false;
        }
        track->track_type = ASS_Track::TRACK_TYPE_ASS;   // as mpv (an enum inside the struct in C++)
        ass_process_codec_private(track, const_cast<char *>(HEADER), (int) sizeof(HEADER) - 1);
        // the line, as FFmpeg's converter writes it ("\N" between lines; braces escaped so they stay text)
        std::string line = "Dialogue: 0,0:00:00.00,0:01:00.00,Default,,0,0,0,,";
        for (char c: text) {
            if (c == '\n') {
                line += "\\N";
            } else if (c == '{' || c == '}') {
                line += '\\';
                line += c;
            } else if (c != '\r') {
                line += c;
            }
        }
        line += "\r\n";
        ass_process_data(track, const_cast<char *>(line.c_str()), (int) line.size());

        // sub/sd_ass.c configure_ass, "converted": a 16:9 picture filling the screen (no margins)
        ass_set_frame_size(r, width, height);
        ass_set_margins(r, 0, 0, 0, 0);
        ass_set_use_margins(r, 1);
        ass_set_line_position(r, 100 - o.subPos);
        ass_set_shaper(r, ASS_SHAPING_COMPLEX);
        ass_set_selective_style_override_enabled(r, ASS_OVERRIDE_BIT_STYLE | ASS_OVERRIDE_BIT_SELECTIVE_FONT_SCALE
                                                    | ASS_OVERRIDE_BIT_ALIGNMENT);
        ASS_Style over;
        memset(&over, 0, sizeof(over));
        setStyle(&over, 288, o);
        ass_set_selective_style_override(r, &over);
        free(over.FontName);
        if (track->default_style >= 0 && track->default_style < track->n_styles) {
            setStyle(track->styles + track->default_style, track->PlayResY, o);
        }
        ass_set_font_scale(r, o.subScale);
        ass_set_hinting(r, ASS_HINTING_NONE);
        ass_set_line_spacing(r, 0);
        ass_set_pixel_aspect(r, 1.0);
        ass_set_storage_size(r, 0, 0);

        int changed = 0;
        ASS_Image *images = ass_render_frame(r, track, 1000, &changed);
        // the drawn part only
        int x0 = width, y0 = height, x1 = 0, y1 = 0;
        for (ASS_Image *i = images; i != nullptr; i = i->next) {
            if (i->w <= 0 || i->h <= 0) {
                continue;
            }
            x0 = std::min(x0, i->dst_x);
            y0 = std::min(y0, i->dst_y);
            x1 = std::max(x1, i->dst_x + i->w);
            y1 = std::max(y1, i->dst_y + i->h);
        }
        if (x1 > x0 && y1 > y0) {
            out.x = x0;
            out.y = y0;
            out.w = x1 - x0;
            out.h = y1 - y0;
            out.rgba.assign((size_t) out.w * (size_t) out.h * 4, 0);
            for (ASS_Image *i = images; i != nullptr; i = i->next) {
                if (i->w > 0 && i->h > 0) {
                    blend(i, out);
                }
            }
        }
        ass_free_track(track);
        return true;
    }
}
