// NG18-FIX4 (not product code): rebuilds console capture pictures on the PC with the engine's CPU code (the GPU draws
// the same bytes: checked on the console every session) and says whether each equals the console's (SHA-256 of I420).
//
//   repro <w> <h> <sources.yuv> <first source index> <outdir> <name> [<src> <phase> <sha|-> ...]
//       each triple: the pair <src> -> <src>+1 at <phase>; writes <outdir>/<name>-<n>.yuv (I420) and one line each
// Build: tools/build.sh <engine dir> (as tests/v7-ng17fix4/tools/build.sh, plus src/core/hash.cpp).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include "core/hash.h"
#include "player/enhance/motion.h"
using namespace enhance;

static bool readFrame(FILE *f, const Image &img) {
    for (const Plane &p: img.p)
        for (int y = 0; y < p.height; y++)
            if (fread(p.row(y), 1, (size_t) p.width, f) != (size_t) p.width) return false;
    return true;
}
static std::string i420(const Image &img) {
    std::string s;
    for (const Plane &p: img.p)
        for (int y = 0; y < p.height; y++) s.append(reinterpret_cast<const char *>(p.row(y)), (size_t) p.width);
    return s;
}

int main(int argc, char **argv) {
    if (argc < 7 || (argc - 7) % 3 != 0) { fprintf(stderr, "usage: see the header\n"); return 2; }
    const int w = atoi(argv[1]), h = atoi(argv[2]), first = atoi(argv[4]);
    const std::string out = argv[5], name = argv[6];
    FILE *f = fopen(argv[3], "rb");
    if (!f) return 1;
    std::vector<std::unique_ptr<Buffer>> frames;
    for (;;) {
        frames.emplace_back(new Buffer);
        frames.back()->resize(w, h);
        if (!readFrame(f, frames.back()->image())) { frames.pop_back(); break; }
    }
    fclose(f);
    PairMotion m;
    Pyramid pa, pb;
    m.resize(w, h); pa.resize(w, h); pb.resize(w, h);
    const Effort eff = effortOf(Quality::High);
    Buffer made;
    made.resize(w, h);
    int same = 0, compared = 0, analysed = -1;
    bool scene = false;
    for (int i = 7, n = 0; i < argc; i += 3, n++) {
        const int src = atoi(argv[i]) - first;
        const double phase = atof(argv[i + 1]);
        const std::string want = argv[i + 2];
        if (src < 0 || src + 1 >= (int) frames.size()) { fprintf(stderr, "source %s not in the file\n", argv[i]); return 1; }
        const Image &a = frames[(size_t) src]->image(), &b = frames[(size_t) src + 1]->image();
        if (analysed != src) {
            pa.build(a.p[0]);
            pb.build(b.p[0]);
            scene = m.analyse(a, pa, b, pb, eff);
            analysed = src;
        }
        const bool ok = scene && m.render(a, b, phase, made.image());
        if (!ok) made.copyFrom(phase <= 0.5 ? a : b);
        const std::string bytes = i420(made.image()), sha = hash::sha256Hex(bytes);
        std::string upper = sha;
        for (char &c: upper) c = (char) toupper((unsigned char) c);
        const bool match = want != "-" && upper == want;
        compared += want != "-";
        same += match;
        FILE *o = fopen((out + "/" + name + "-" + std::to_string(n) + ".yuv").c_str(), "wb");
        fwrite(bytes.data(), 1, bytes.size(), o);
        fclose(o);
        printf("%s %d: pair %d->%d phase %.3f %s %s%s\n", name.c_str(), n, src + first, src + first + 1, phase,
               ok ? "made" : (scene ? "refused" : "cut"), upper.substr(0, 16).c_str(),
               want == "-" ? "" : match ? " = console" : " DIFFERS from console");
    }
    printf("%s: %d of %d equal the console's\n", name.c_str(), same, compared);
    return 0;
}
