// NG18-FIX5 (not product code): the PC twin of a console capture that carries its made pictures' own sources
// (capture kind "pair-source", NG18-FIX5). Every made picture is rebuilt with the engine's CPU code from the two
// sources it was drawn from, at its phase, and compared with the console's (SHA-256 of I420; the GPU draws the same
// bytes, checked on the console every session).
//
//   capture_twin <capture.y4m> <capture.txt> <outdir> [broadcast 0|1]
//       broadcast 1: the live rules (capture-pitch plays with them). Writes <outdir>/twin-<frame>.yuv: four I420
//       pictures, source A | the console's made picture | the PC's | source B, and one line per made picture.
//       A sheet: ffmpeg -f rawvideo -pix_fmt yuv420p -s WxH -i twin-<frame>.yuv -vf tile=4x1 sheet.png
// Build: tools/build.sh <engine dir> (the working tree: .)
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#include "core/hash.h"
#include "player/enhance/motion.h"
using namespace enhance;

namespace {
    struct Entry {
        std::string kind, sha;
        unsigned long long pair = 0;
        double time = 0, phase = 0;
        int quality = 0;
        std::string bytes;   // I420
    };

    void load(const std::string &bytes, const Image &img) {
        size_t at = 0;
        for (const Plane &p: img.p)
            for (int y = 0; y < p.height; y++, at += (size_t) p.width) memcpy(p.row(y), bytes.data() + at, (size_t) p.width);
    }
    std::string i420(const Image &img) {
        std::string s;
        for (const Plane &p: img.p)
            for (int y = 0; y < p.height; y++) s.append(reinterpret_cast<const char *>(p.row(y)), (size_t) p.width);
        return s;
    }
}

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: see the header\n"); return 2; }
    const std::string out = argv[3];
    const bool broadcast = argc > 4 && atoi(argv[4]) != 0;
    std::ifstream y4m(argv[1], std::ios::binary), txt(argv[2]);
    if (!y4m || !txt) { fprintf(stderr, "cannot read the capture\n"); return 1; }
    std::string head;
    std::getline(y4m, head);
    int w = 0, h = 0;
    {
        std::istringstream p(head);
        for (std::string t; p >> t;) {
            if (t[0] == 'W') w = atoi(t.c_str() + 1);
            if (t[0] == 'H') h = atoi(t.c_str() + 1);
        }
    }
    if (w <= 0 || h <= 0 || (w & 1) || (h & 1)) { fprintf(stderr, "not a capture: %s\n", head.c_str()); return 1; }
    const size_t one = (size_t) w * h * 3 / 2;
    std::vector<Entry> all;
    for (std::string line; std::getline(txt, line);) {
        if (line.empty() || line[0] == '#') continue;
        Entry e;
        std::string frame, gpu, at;
        std::istringstream p(line);
        p >> frame >> e.time >> e.kind >> e.pair >> e.phase >> e.quality >> gpu >> at >> e.sha;
        std::string tag;
        std::getline(y4m, tag);
        e.bytes.resize(one);
        if (tag != "FRAME" || !y4m.read(&e.bytes[0], (std::streamsize) one)) {
            fprintf(stderr, "the Y4M ends before frame %s\n", frame.c_str());
            return 1;
        }
        for (char &c: e.sha) c = (char) toupper((unsigned char) c);
        all.push_back(std::move(e));
    }
    // a pair's sources: its own, or the neighbouring pair's that is the same picture (captured once)
    std::map<std::pair<unsigned long long, int>, const Entry *> sources;
    for (const Entry &e: all)
        if (e.kind == "pair-source") sources[{e.pair, (int) std::lround(e.phase)}] = &e;
    auto sourceOf = [&](unsigned long long pair, int which) -> const Entry * {
        auto f = sources.find({pair, which});
        if (f != sources.end()) return f->second;
        f = which == 0 ? sources.find({pair - 1, 1}) : sources.find({pair + 1, 0});
        return f != sources.end() ? f->second : nullptr;
    };
    PairMotion m;
    Pyramid pa, pb;
    m.resize(w, h);
    pa.resize(w, h);
    pb.resize(w, h);
    Buffer a, b, made;
    a.resize(w, h);
    b.resize(w, h);
    made.resize(w, h);
    unsigned long long analysed = ~0ull;
    bool scene = false;
    int same = 0, compared = 0, missing = 0;
    for (size_t i = 0; i < all.size(); i++) {
        const Entry &e = all[i];
        if (e.kind != "made") continue;
        const Entry *sa = sourceOf(e.pair, 0), *sb = sourceOf(e.pair, 1);
        if (sa == nullptr || sb == nullptr) {
            printf("frame %zu: pair %llu phase %.6f: its sources are not in the capture\n", i, e.pair, e.phase);
            missing++;
            continue;
        }
        Effort eff = effortOf((Quality) e.quality);
        eff.broadcast = broadcast;
        if (analysed != e.pair) {
            load(sa->bytes, a.image());
            load(sb->bytes, b.image());
            pa.build(a.image().p[0]);
            pb.build(b.image().p[0]);
            scene = m.analyse(a.image(), pa, b.image(), pb, eff);
            analysed = e.pair;
        }
        const bool ok = scene && m.render(a.image(), b.image(), e.phase, made.image());
        if (!ok) made.copyFrom(e.phase <= 0.5 ? a.image() : b.image());
        const std::string bytes = i420(made.image());
        std::string sha = hash::sha256Hex(bytes);
        for (char &c: sha) c = (char) toupper((unsigned char) c);
        const bool match = sha == e.sha;
        compared++;
        same += match;
        FILE *o = fopen((out + "/twin-" + std::to_string(i) + ".yuv").c_str(), "wb");
        if (o == nullptr) { fprintf(stderr, "cannot write to %s\n", out.c_str()); return 1; }
        fwrite(sa->bytes.data(), 1, one, o);
        fwrite(e.bytes.data(), 1, one, o);
        fwrite(bytes.data(), 1, one, o);
        fwrite(sb->bytes.data(), 1, one, o);
        fclose(o);
        printf("frame %zu: pair %llu phase %.6f %s, PC %s %s\n", i, e.pair, e.phase, ok ? "made" : scene ? "refused" : "cut",
               sha.substr(0, 16).c_str(), match ? "= console" : "DIFFERS from console");
    }
    printf("%d of %d made pictures equal the console's%s\n", same, compared,
           missing ? (", " + std::to_string(missing) + " without their sources").c_str() : "");
    return compared > 0 && same == compared && missing == 0 ? 0 : 1;
}
