// V7 Player 1.0.0: the patched FreeType 2.10.1 / FriBidi 1.0.4 / libass 0.14.0 against the unpatched ones (PC check).
//   render_check hash <font> <font2>   prints one FNV-1a hash per rendered time of a script using ordinary tags (\t, \fad,
//                                      \move, \frz, \blur, karaoke, right-to-left Arabic and Hebrew): both stacks must
//                                      print the same
//   render_check nested <font> <depth> renders a line with <depth> nested \t() (CVE-2020-24994)
#include <ass/ass.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *HEADER =
    "[Script Info]\nScriptType: v4.00+\nPlayResX: 1280\nPlayResY: 720\nWrapStyle: 0\n\n"
    "[V4+ Styles]\nFormat: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, "
    "Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, "
    "MarginR, MarginV, Encoding\n"
    "Style: Default,V7,48,&H00FFFFFF,&H000000FF,&H00000000,&H80000000,0,0,0,0,100,100,0,0,1,2,1,2,40,40,40,1\n\n"
    "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";

static const char *EVENTS =
    "Dialogue: 0,0:00:00.00,0:00:05.00,Default,,0,0,0,,{\\t(0,4000,\\frz30\\fscx150\\c&H00FF00&)}Animated line\n"
    "Dialogue: 0,0:00:00.00,0:00:05.00,Default,,0,0,0,,{\\fad(500,500)\\move(100,100,900,300)\\blur2}Moving, fading\n"
    "Dialogue: 0,0:00:00.00,0:00:05.00,Default,,0,0,0,,{\\k50}Ka{\\k50}ra{\\k50}o{\\k50}ke {\\t(\\alpha&H80&)}end\n"
    "Dialogue: 0,0:00:00.00,0:00:05.00,Default,,0,0,0,,{\\an8}\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 123 "
    "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d abc\n";

static ASS_Renderer *renderer(ASS_Library **lib, const char *font) {
    *lib = ass_library_init();
    ASS_Renderer *r = ass_renderer_init(*lib);
    ass_set_frame_size(r, 1280, 720);
    ass_set_fonts(r, font, "V7", ASS_FONTPROVIDER_NONE, NULL, 0);
    return r;
}

static uint64_t hash_frame(ASS_Image *img) {
    uint64_t h = 1469598103934665603ULL;
    for (; img; img = img->next) {
        int meta[5] = {img->w, img->h, img->dst_x, img->dst_y, (int) img->color};
        for (size_t i = 0; i < sizeof meta; i++) h = (h ^ ((unsigned char *) meta)[i]) * 1099511628211ULL;
        for (int y = 0; y < img->h; y++)
            for (int x = 0; x < img->w; x++) h = (h ^ img->bitmap[y * img->stride + x]) * 1099511628211ULL;
    }
    return h;
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    ASS_Library *lib;
    ASS_Renderer *r = renderer(&lib, argv[2]);
    if (!strcmp(argv[1], "hash")) {
        char script[8192];
        snprintf(script, sizeof script, "%s%s", HEADER, EVENTS);
        ASS_Track *t = ass_read_memory(lib, script, strlen(script), NULL);
        for (long ms = 0; ms <= 4500; ms += 250) {
            int changed;
            printf("%ld %016llx\n", ms, (unsigned long long) hash_frame(ass_render_frame(r, t, ms, &changed)));
        }
        return 0;
    }
    int depth = atoi(argv[3]);
    size_t n = strlen(HEADER) + 200 + (size_t) depth * 8;
    char *script = malloc(n), *p = script;
    p += sprintf(p, "%sDialogue: 0,0:00:00.00,0:00:05.00,Default,,0,0,0,,{", HEADER);
    for (int i = 0; i < depth; i++) p += sprintf(p, "\\t(");
    p += sprintf(p, "\\frz10");
    for (int i = 0; i < depth; i++) *p++ = ')';
    p += sprintf(p, "}Nested\n");
    ASS_Track *t = ass_read_memory(lib, script, (size_t) (p - script), NULL);
    int changed;
    ASS_Image *img = ass_render_frame(r, t, 1000, &changed);
    printf("rendered (%s)\n", img ? "picture" : "no picture");
    return 0;
}
