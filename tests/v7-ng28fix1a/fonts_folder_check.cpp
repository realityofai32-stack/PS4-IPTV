// NG28-FIX1A (from NG28-FIX2), PC: mpv's fonts folder served from memory (src/player/subtitle_font_cache.h Folder, the link wrap
// of ass_set_fonts_dir in src/player/subtitle_probe.cpp) draws exactly what libass draws when it reads the folder
// itself, and libass reads no folder once it is kept.
//
// The console's libass 0.14.0 / FreeType / FriBidi (build/host-ass, as tests/v7-ng26fix2), V7's wraps linked with
// -Wl,--wrap=... as CMakeLists.txt does for the PS4. libass is set up as mpv 0.34.1 does for every new text track:
// ass_library_init, ass_set_fonts_dir(<config-dir>/fonts) (sub/ass_mp.c mp_ass_init), ass_renderer_init,
// ass_set_fonts(<config-dir>/subfont.ttf, "sans-serif", autodetect) (mp_ass_configure_fonts). The folder holds V7's
// three style fonts (src/player/subtitle_font.cpp EXTRA_FONTS); the lines ask for each of them by family.
//   0. the folder empty: the lines in those families look different (the check can see the folder's fonts)
//   1. libass reads the folder (from disk): pictures A
//   2. the folder kept (subfontcache::preloadFolder), then renamed away: the same pictures A, the folder never read
//   3. the same folder named "<dir>//./fonts/": served too
//   fonts_folder_check <repo> <scratch dir>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

extern "C" {
#include <ass/ass.h>
}

#include "../../src/platform/fs.h"
#include "../../src/player/subtitle_font_cache.h"
#include "../../src/player/subtitle_probe.h"

extern "C" struct sub_bitmaps *sub_get_bitmaps(void *, ...) { return nullptr; }   // the probe wraps it; no mpv here

namespace {
    const char *const SCRIPT =
        "[Script Info]\nScriptType: v4.00+\nPlayResX: 1920\nPlayResY: 1080\nWrapStyle: 0\n\n"
        "[V4+ Styles]\nFormat: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, "
        "Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, "
        "MarginL, MarginR, MarginV, Encoding\n"
        "Style: Default,sans-serif,55,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,3,0,2,60,60,60,1\n"
        "Style: Deja,DejaVu Sans,58,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,3,0,2,60,60,60,1\n"
        "Style: Inter,Inter,58,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,3,0,2,60,60,60,1\n"
        "Style: Serif,Instrument Serif,62,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,3,0,2,60,60,60,1\n\n"
        "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
        "Dialogue: 0,0:00:01.00,0:00:03.50,Default,,0,0,0,,\xC5\x9E" "imdi de\xC4\x9Fil, \xC4\xB0stanbul'a gidiyoruz.\n"
        "Dialogue: 0,0:00:04.00,0:00:06.50,Deja,,0,0,0,,\xC3\x87\xC4\xB1\xC4\x9F d\xC3\xBC\xC5\x9Ft\xC3\xBC: a\xC4\x9F"
        "a\xC3\xA7lar, \xC3\xB6\xC4\x9Fle g\xC3\xBCne\xC5\x9Fi.\n"
        "Dialogue: 0,0:00:07.00,0:00:09.50,Inter,,0,0,0,,I\xC5\x9F\xC4\xB1k s\xC3\xB6nd\xC3\xBC m\xC3\xBC? G\xC3\xB6zl"
        "\xC3\xBC\xC4\x9F\xC3\xBCm nerede?\n"
        "Dialogue: 0,0:00:10.00,0:00:12.50,Serif,,0,0,0,,\xC4\xB0yi geceler, sevgili dinleyiciler.\n";

    uint64_t fnv(uint64_t h, const void *data, size_t n) {
        const unsigned char *p = static_cast<const unsigned char *>(data);
        for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
        return h;
    }

    // as mpv makes a track's libass: one hash per frame of every picture, 0.25 s steps over the lines
    std::vector<uint64_t> render(const std::string &config, const std::string &fontsDir, long &pictures, double &setupMs) {
        ASS_Library *lib = ass_library_init();
        ass_set_fonts_dir(lib, fontsDir.c_str());
        ass_set_extract_fonts(lib, 1);
        ASS_Renderer *r = ass_renderer_init(lib);
        ass_set_frame_size(r, 1920, 1080);
        ass_set_storage_size(r, 1920, 1080);
        const auto t0 = std::chrono::steady_clock::now();
        ass_set_fonts(r, fs::join(config, "subfont.ttf").c_str(), "sans-serif", ASS_FONTPROVIDER_AUTODETECT, nullptr, 1);
        setupMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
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

    bool copy(const std::string &from, const std::string &to) {
        std::string bytes;
        return fs::readFile(from, bytes, 16u * 1024 * 1024) && !bytes.empty() && fs::writeFileReplace(to, bytes);
    }
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: fonts_folder_check <repo> <scratch dir>\n");
        return 2;
    }
    const std::string repo = argv[1], config = std::string(argv[2]) + "/mpv", fonts = config + "/fonts";
    const std::string away = config + "/fonts-renamed", empty = config + "/fonts-empty";
    int failures = 0;
    auto check = [&failures](bool ok, const char *what) {
        printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        failures += !ok;
    };
    fs::ensureDir(fonts);
    fs::ensureDir(empty);
    check(copy(repo + "/third_party/fonts-subtitles/V7Subtitles.ttf", config + "/subfont.ttf")
          && copy(repo + "/third_party/inter/Inter-Regular.ttf", fonts + "/Inter-Regular.ttf")
          && copy(repo + "/third_party/fonts-fallback/DejaVuSans.ttf", fonts + "/DejaVuSans.ttf")
          && copy(repo + "/third_party/instrument-serif/InstrumentSerif-Regular.ttf", fonts + "/InstrumentSerif-Regular.ttf")
          && copy(repo + "/third_party/inter/Inter-Regular.ttf", fonts + "/.hidden-copy.ttf"),
          "mpv's config folder as the app fills it (and a hidden file, which libass skips)");

    long p0 = 0, p1 = 0, p2 = 0, p3 = 0;
    double s0 = 0, s1 = 0, s2 = 0, s3 = 0;
    subprobe::reset();
    const std::vector<uint64_t> none = render(config, empty, p0, s0);
    const std::vector<uint64_t> disk = render(config, fonts, p1, s1);
    const subprobe::Stats a = subprobe::peek();
    printf("empty folder: %ld pictures; read from disk: %ld pictures, font set-up %.2f ms; folder from disk %llu, "
           "from memory %llu, set-ups %llu\n", p0, p1, s1, a.folderFromDisk, a.folderFromMemory, a.fontSetups);
    check(p1 > 0 && none != disk, "the folder's fonts change the pictures (the check can see them)");
    check(a.folderFromDisk == 2 && a.folderFromMemory == 0 && a.fontSetups == 2, "without the cache libass reads the folder");

    std::string error;
    check(subfontcache::preloadFolder(fonts, 8u * 1024 * 1024, 16u * 1024 * 1024, &error), "the folder is kept in memory");
    const subfontcache::Folder *kept = subfontcache::keptFolder();
    check(kept != nullptr && kept->fonts.size() == 3 && kept->fonts[0].name == "DejaVuSans.ttf"
          && kept->fonts[1].name == "InstrumentSerif-Regular.ttf" && kept->fonts[2].name == "Inter-Regular.ttf",
          "its three fonts by name, the hidden file left out as libass leaves it out");
    check(std::rename(fonts.c_str(), away.c_str()) == 0 && !fs::exists(fonts), "the folder is gone (renamed away)");

    subprobe::reset();
    const std::vector<uint64_t> memory = render(config, fonts, p2, s2);
    const subprobe::Stats b = subprobe::peek();
    printf("from memory: %ld pictures, font set-up %.2f ms; folder from disk %llu, from memory %llu\n", p2, s2,
           b.folderFromDisk, b.folderFromMemory);
    check(b.folderFromMemory == 1 && b.folderFromDisk == 0, "with the cache no folder is read");
    check(p2 == p1 && memory == disk, "the same pictures, pixel for pixel, as from the folder on disk");

    subprobe::reset();
    const std::vector<uint64_t> spelled = render(config, config + "//./fonts/", p3, s3);
    const subprobe::Stats c = subprobe::peek();
    check(c.folderFromMemory == 1 && p3 == p1 && spelled == disk, "the same folder named another way is served too");

    std::rename(away.c_str(), fonts.c_str());
    printf("%s: %d failure(s)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
