// NG18: the console's capture-restore pictures (capture/<session>-capture-restore.y4m + .txt from the report ZIP)
// against the processor's twin. Every captured source picture must carry a restoration (none "off"), and its bytes must
// be exactly the twin's restoration, at the logged strength, of the same decoded picture: what the console's GPU
// restored and showed is what was measured on the PC. With the master frames: blocking (restoration::measure) and
// Y-PSNR of the decoded and of the shown picture against the master.
//
//   check_capture <capture.y4m> <capture.txt> <decoded.yuv> <fps> [master.yuv]
//   check_capture --make <decoded.yuv> <W> <H> <fps> <from s> <frames> <out base> [wrong frame]   (self-test input)
//
// decoded.yuv: the source file as I420 frames from media time 0 (ffmpeg -f rawvideo -pix_fmt yuv420p).
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "player/enhance/restoration.h"

using Bytes = std::vector<uint8_t>;

static bool readFrame(FILE *f, long index, int w, int h, Bytes &out) {
    const size_t size = (size_t) w * h * 3 / 2;
    out.resize(size);
    return fseek(f, index * (long) size, SEEK_SET) == 0 && fread(out.data(), 1, size, f) == size;
}

// NG18-FIX1: the whole restoration (the coarse colour stage too); an empty strength leaves the picture as it is
static Bytes restore(const Bytes &in, int w, int h, const restoration::Strength &s) {
    if (!s.any()) return in;
    Bytes out(in.size()), src = in;
    const size_t chroma = (size_t) (w / 2) * (h / 2);
    const restoration::Plane i[3] = {{src.data(), w}, {src.data() + (size_t) w * h, w / 2},
                                     {src.data() + (size_t) w * h + chroma, w / 2}};
    const restoration::Plane o[3] = {{out.data(), w}, {out.data() + (size_t) w * h, w / 2},
                                     {out.data() + (size_t) w * h + chroma, w / 2}};
    restoration::restorePicture(i, o, w, h, s);
    return out;
}

static double psnr(const uint8_t *a, const uint8_t *b, size_t n) {
    double e = 0;
    for (size_t i = 0; i < n; i++) e += (double) (a[i] - b[i]) * (a[i] - b[i]);
    return e == 0 ? 99 : 10 * std::log10(255.0 * 255.0 * (double) n / e);
}

static bool parseStrength(const std::string &t, restoration::Strength &s) {
    if (t == "clean") {   // NG18-FIX1: measured clean: restoration's result is the decoded picture
        s = restoration::Strength();
        return true;
    }
    return restoration::parse(t, s);
}

static int make(char **a, int n) {
    if (n < 7) return 2;
    const int w = atoi(a[1]), h = atoi(a[2]), frames = atoi(a[5]), wrong = n > 7 ? atoi(a[7]) : -1;
    const double fps = atof(a[3]), from = atof(a[4]);
    FILE *in = fopen(a[0], "rb");
    std::ofstream y4m(std::string(a[6]) + ".y4m", std::ios::binary), txt(std::string(a[6]) + ".txt");
    if (!in || !y4m || !txt) return 2;
    y4m << "YUV4MPEG2 W" << w << " H" << h << " F60:1 Ip A1:1 C420jpeg\n";
    txt << "# frame  media_time_s  kind  pair  phase  quality  gpu  captured_at_s  sha256(I420)  restoration\n";
    restoration::Adaptive adaptive;
    Bytes f;
    for (int i = 0; i < frames; i++) {
        const long k = std::lround(from * fps) + i;
        if (!readFrame(in, k, w, h, f)) return 2;
        const restoration::Strength s = adaptive.next(restoration::measure(f.data(), w, w, h), w, h);
        Bytes out = restore(f, w, h, s);
        if (i == wrong) out[(size_t) w * h / 2 + 7] ^= 1;
        y4m << "FRAME\n";
        y4m.write((const char *) out.data(), (std::streamsize) out.size());
        char line[256];
        snprintf(line, sizeof line, "%d  %.6f  source  0  0.000  0  1  0.0000  -  %s\n", i, k / fps,
                 s.any() ? restoration::fields(s).c_str() : "clean");
        txt << line;
    }
    fclose(in);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && std::string(argv[1]) == "--make") return make(argv + 2, argc - 2);
    if (argc < 5) {
        fprintf(stderr, "usage: check_capture capture.y4m capture.txt decoded.yuv fps [master.yuv]\n");
        return 2;
    }
    std::ifstream y4m(argv[1], std::ios::binary);
    std::string head;
    std::getline(y4m, head);
    int w = 0, h = 0;
    for (std::istringstream fields(head); fields;) {
        std::string f;
        fields >> f;
        if (!f.empty() && f[0] == 'W') w = atoi(f.c_str() + 1);
        if (!f.empty() && f[0] == 'H') h = atoi(f.c_str() + 1);
    }
    FILE *decoded = fopen(argv[3], "rb"), *master = argc > 5 ? fopen(argv[5], "rb") : nullptr;
    if (head.compare(0, 9, "YUV4MPEG2") != 0 || w <= 0 || h <= 0 || !decoded || (argc > 5 && !master)) {
        fprintf(stderr, "cannot read the inputs\n");
        return 2;
    }
    const double fps = atof(argv[4]);
    const size_t size = (size_t) w * h * 3 / 2;
    std::ifstream txt(argv[2]);
    int sources = 0, exact = 0, off = 0, made = 0, clean = 0;
    double blockIn = 0, blockOut = 0, psnrIn = 0, psnrOut = 0;
    Bytes shown(size), source, truth;
    for (std::string line; std::getline(txt, line);) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream p(line);
        std::string frame, time, kind, pair, phase, quality, gpu, at, sha, restored;
        p >> frame >> time >> kind >> pair >> phase >> quality >> gpu >> at >> sha >> restored;
        std::string tag;
        std::getline(y4m, tag);
        if (tag.compare(0, 5, "FRAME") != 0 || !y4m.read((char *) shown.data(), (std::streamsize) size)) {
            fprintf(stderr, "the .y4m has fewer pictures than the .txt\n");
            return 1;
        }
        if (kind == "made") {
            made++;
            continue;
        }
        sources++;
        const long k = std::lround(atof(time.c_str()) * fps);
        restoration::Strength s;
        if (restored == "off") {
            off++;
            printf("frame %s at %s s: shown WITHOUT restoration\n", frame.c_str(), time.c_str());
            continue;
        }
        clean += restored == "clean";
        if (!parseStrength(restored, s) || !readFrame(decoded, k, w, h, source)) {
            printf("frame %s at %s s: no strength or no decoded picture %ld\n", frame.c_str(), time.c_str(), k);
            continue;
        }
        const Bytes twin = restore(source, w, h, s);
        const bool same = twin == shown;
        exact += same;
        const restoration::Defects before = restoration::measure(source.data(), w, w, h),
                                   after = restoration::measure(shown.data(), w, w, h);
        blockIn += before.blocking;
        blockOut += after.blocking;
        char extra[128] = "";
        if (master && readFrame(master, k, w, h, truth)) {
            const double a = psnr(source.data(), truth.data(), (size_t) w * h), b = psnr(shown.data(), truth.data(), (size_t) w * h);
            psnrIn += a;
            psnrOut += b;
            snprintf(extra, sizeof extra, ", Y-PSNR vs master %.2f -> %.2f dB", a, b);
        }
        printf("frame %s at %s s (source %ld), strength %s: %s twin; blocking %.3f -> %.3f%s\n", frame.c_str(),
               time.c_str(), k, restored.c_str(), same ? "same as the" : "DIFFERS from the", before.blocking,
               after.blocking, extra);
    }
    const int compared = sources - off;
    printf("%d source pictures (%d made pictures not compared): %d exactly the twin's (%d of them measured clean: as "
           "decoded), %d without restoration\n", sources, made, exact, clean, off);
    if (compared > 0) {
        printf("mean blocking %.3f -> %.3f", blockIn / compared, blockOut / compared);
        if (master) printf(", mean Y-PSNR vs master %.2f -> %.2f dB", psnrIn / compared, psnrOut / compared);
        printf("\n");
    }
    const bool pass = sources > 0 && off == 0 && exact == sources;
    printf("%s\n", pass ? "PASS: every captured picture restored, exactly as on the PC"
                        : "FAIL: a captured picture was not restored, or not as on the PC");
    return pass ? 0 : 1;
}
