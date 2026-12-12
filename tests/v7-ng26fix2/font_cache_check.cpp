// NG26-FIX2, PC: the subtitle font served from memory (src/player/subtitle_font_cache.h) draws exactly what the file
// draws, and libass / FreeType never read the file once it is kept.
//
// The console's libass 0.14.0 / FreeType 2.10.1 / FriBidi 1.0.4 (build/host-ass: no fontconfig, no HarfBuzz, as the
// PS4 build), V7's own link wraps (src/player/subtitle_probe.cpp, compiled with V7_SUBPROBE_HOST and linked with
// -Wl,--wrap=... as CMakeLists.txt does for the PS4) and V7's font cache. libass is set up as mpv 0.34.1's sd_ass.c /
// ass_mp.c does on the console: the default font <config-dir>/subfont.ttf, family "sans-serif", no font provider.
// Lines in two styles: mpv's SubRip style (sans-serif) and an ASS style asking for "Arial" (absent: the default font).
//
//   1. the file: libass opens subfont.ttf (FT_New_Face from the file)
//   2. kept in memory (subfontcache::preload), then the file renamed away: the same pictures, nothing opened from a file
//   3. the same with the path spelled "<dir>//./subfont.ttf" (as another caller could build it)
//   NG27, "refused" (a process of its own: the first kept font stays for the run): the bytes kept are not a font
//   FreeType accepts (the file replaced after they were read); libass still gets the font, from the file, and draws
//   exactly what the file draws.
// Every picture (each ass_image's size, position, colour and pixels) is hashed per frame; the runs must be identical.
//   font_cache_check <V7Subtitles.ttf> <scratch dir> [refused]
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include <ass/ass.h>
}

#include "../../src/platform/fs.h"
#include "../../src/player/subtitle_font_cache.h"
#include "../../src/player/subtitle_probe.h"

// the probe wraps mpv's sub_get_bitmaps too; this harness has no mpv
extern "C" struct sub_bitmaps *sub_get_bitmaps(void *, ...) { return nullptr; }

namespace {
    const char *const SCRIPT =
        "[Script Info]\nScriptType: v4.00+\nPlayResX: 1920\nPlayResY: 1080\nWrapStyle: 0\n\n"
        "[V4+ Styles]\nFormat: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, "
        "Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, "
        "MarginL, MarginR, MarginV, Encoding\n"
        "Style: Default,sans-serif,55,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,3,0,2,60,60,60,1\n"
        "Style: Arial,Arial,64,&H00FFFFFF,&H000000FF,&H00000000,&H64000000,-1,0,0,0,100,100,0,0,1,3,1,2,60,60,60,1\n\n"
        "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
        "Dialogue: 0,0:00:01.00,0:00:03.50,Default,,0,0,0,,\xC5\x9E" "imdi de\xC4\x9Fil, \xC4\xB0stanbul'a gidiyoruz.\n"
        "Dialogue: 0,0:00:04.00,0:00:06.50,Default,,0,0,0,,\xC3\x87\xC4\xB1\xC4\x9F d\xC3\xBC\xC5\x9Ft\xC3\xBC: a\xC4\x9F"
        "a\xC3\xA7lar, \xC3\xB6\xC4\x9Fle g\xC3\xBCne\xC5\x9Fi.\n"
        "Dialogue: 0,0:00:07.00,0:00:09.50,Arial,,0,0,0,,I\xC5\x9F\xC4\xB1k s\xC3\xB6nd\xC3\xBC m\xC3\xBC? G\xC3\xB6zl"
        "\xC3\xBC\xC4\x9F\xC3\xBCm nerede?\n"
        "Dialogue: 0,0:00:10.00,0:00:12.50,Arial,,0,0,0,,\xC4\xB0yi geceler, sevgili dinleyiciler. \xD8\xB4\xD9\x83"
        "\xD8\xB1\xD8\xA7\xD9\x8B \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D\n";

    uint64_t fnv(uint64_t h, const void *data, size_t n) {
        const unsigned char *p = static_cast<const unsigned char *>(data);
        for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
        return h;
    }

    // one hash per frame of every picture libass gives at 0.25 s steps over the lines
    std::vector<uint64_t> render(const std::string &font, long &pictures) {
        ASS_Library *lib = ass_library_init();
        ASS_Renderer *r = ass_renderer_init(lib);
        ass_set_frame_size(r, 1920, 1080);
        ass_set_storage_size(r, 1920, 1080);
        ass_set_fonts(r, font.c_str(), "sans-serif", ASS_FONTPROVIDER_AUTODETECT, nullptr, 1);   // as mpv's ass_mp.c
        std::string script = SCRIPT;
        ASS_Track *t = ass_read_memory(lib, &script[0], script.size(), nullptr);
        std::vector<uint64_t> out;
        pictures = 0;
        for (long long ms = 0; t != nullptr && ms <= 13000; ms += 250) {
            int change = 0;
            uint64_t h = 1469598103934665603ull;
            for (ASS_Image *img = ass_render_frame(r, t, ms, &change); img != nullptr; img = img->next) {
                const int head[5] = {img->w, img->h, img->dst_x, img->dst_y, (int) img->color};
                h = fnv(h, head, sizeof(head));
                for (int y = 0; y < img->h; y++) h = fnv(h, img->bitmap + (size_t) y * img->stride, (size_t) img->w);
                pictures++;
            }
            out.push_back(h);
        }
        if (t) ass_free_track(t);
        ass_renderer_done(r);
        ass_library_done(lib);
        return out;
    }
}

int main(int argc, char **argv) {
    const bool refused = argc == 4 && std::string(argv[3]) == "refused";
    if (argc != 3 && !refused) {
        fprintf(stderr, "usage: font_cache_check <V7Subtitles.ttf> <scratch dir> [refused]\n");
        return 2;
    }
    const std::string dir = std::string(argv[2]) + "/mpv";
    fs::ensureDir(dir);
    std::string bytes;
    if (!fs::readFile(argv[1], bytes, 8u * 1024 * 1024) || bytes.empty()) {
        fprintf(stderr, "FAIL: cannot read %s\n", argv[1]);
        return 1;
    }
    const std::string font = fs::join(dir, "subfont.ttf"), away = fs::join(dir, "subfont-renamed.ttf");
    fs::removeFile(away);
    if (!fs::writeFileReplace(font, bytes)) {
        fprintf(stderr, "FAIL: cannot write %s\n", font.c_str());
        return 1;
    }
    int failures = 0;
    auto check = [&failures](bool ok, const char *what) {
        printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        failures += !ok;
    };

    long filePictures = 0;
    subprobe::reset();
    const std::vector<uint64_t> fromFile = render(font, filePictures);
    if (refused) {
        // NG27: bytes that are no font are kept for subfont.ttf (the real font written back over it afterwards)
        const std::string bad(4096, 'x');
        std::string error;
        check(fs::writeFileReplace(font, bad) && subfontcache::preload(font, 8u * 1024 * 1024, &error), "a non-font is kept");
        check(fs::writeFileReplace(font, bytes), "the font file is back");
        long pictures = 0;
        subprobe::reset();
        const std::vector<uint64_t> got = render(font, pictures);
        const subprobe::Stats st = subprobe::peek();
        printf("refused: %ld pictures; fonts opened from files %llu, kept %llu\n", pictures, st.fileFaces, st.keptFaces);
        check(st.keptFaces == 0 && st.fileFaces >= 1, "FreeType refused the kept bytes: the file was opened instead");
        check(pictures == filePictures && got == fromFile, "the same pictures, pixel for pixel, as from the file");
        printf("%s: %d failure(s)\n", failures ? "FAILED" : "ALL PASSED", failures);
        return failures ? 1 : 0;
    }
    const subprobe::Stats a = subprobe::peek();
    printf("file:    %ld pictures in %zu frames; fonts opened from files %llu, kept %llu, from memory %llu; "
           "worst render %.2f ms\n", filePictures, fromFile.size(), a.fileFaces, a.keptFaces, a.memoryFaces, a.renderMaxMs);
    check(filePictures > 0 && a.fileFaces >= 1 && a.keptFaces == 0, "without the cache libass opens subfont.ttf from its file");

    std::string error;
    check(subfontcache::preload(font, 8u * 1024 * 1024, &error), "the font is kept in memory");
    check(std::rename(font.c_str(), away.c_str()) == 0 && !fs::exists(font), "the file is gone (renamed away)");

    long memoryPictures = 0;
    subprobe::reset();
    const std::vector<uint64_t> fromMemory = render(font, memoryPictures);
    const subprobe::Stats b = subprobe::peek();
    printf("memory:  %ld pictures in %zu frames; fonts opened from files %llu, kept %llu, from memory %llu; "
           "worst render %.2f ms\n", memoryPictures, fromMemory.size(), b.fileFaces, b.keptFaces, b.memoryFaces, b.renderMaxMs);
    check(b.fileFaces == 0 && b.keptFaces >= 1, "with the cache nothing is opened from a file");
    check(memoryPictures == filePictures && fromMemory == fromFile, "the same pictures, pixel for pixel, as from the file");

    long otherPictures = 0;
    subprobe::reset();
    const std::vector<uint64_t> otherSpelling = render(dir + "//./subfont.ttf", otherPictures);
    const subprobe::Stats c = subprobe::peek();
    printf("spelled: %ld pictures; fonts opened from files %llu, kept %llu\n", otherPictures, c.fileFaces, c.keptFaces);
    check(c.fileFaces == 0 && c.keptFaces >= 1 && otherSpelling == fromFile, "the same file named another way is served too");

    std::rename(away.c_str(), font.c_str());
    printf("%s: %d failure(s)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
